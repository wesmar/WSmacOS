// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "vmm/Network.h"
#include "support/Handle.h"
#include "support/Json.h"
#include "support/Text.h"
#include <computenetwork.h>
#include <objbase.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <format>
#include <future>
#include <iterator>
#include <memory>
#include <optional>
#include <span>
#include <thread>
#include <vector>

#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "computenetwork.lib")
#pragma comment(lib, "ole32.lib")

namespace WM::Vmm {
namespace {

constexpr GUID kDefaultSwitch{0xc08cb7b8, 0x9b3c, 0x408e, {0x8e, 0x30, 0x5e, 0x16, 0xa3, 0xae, 0xb4, 0x44}};
constexpr GUID kOwn{0x110d628c, 0x157f, 0x443a, {0xa8, 0x51, 0x07, 0x25, 0x99, 0xc0, 0x50, 0x84}};
// The flags are those of the "Default Switch": DNS 1, DHCP 2, not kept over a restart of Windows 8. Windows chooses the
// addresses.
constexpr wchar_t kOwnDocument[] = LR"({"Name":"WSmacOS","Type":"ICS","IsolateSwitch":true,"Flags":11})";
// The network has to be named here too, a document without it is refused with E_FAIL.
constexpr wchar_t kEndpoint[] = LR"({{"Name":"{}","HostComputeNetwork":"{}",{}"SchemaVersion":{{"Major":2,"Minor":0}}}})";

constexpr std::chrono::seconds kPatience{20}, kFarewell{5};  // a healthy Windows takes a quarter of a second

std::unexpected<std::wstring> Error(HRESULT hr) { return Fail(ErrorText(Text::Get(IDS_ERR_NETWORK), static_cast<unsigned long>(hr))); }

struct TaskMemory {
    void operator()(wchar_t* text) const noexcept { CoTaskMemFree(text); }
};
struct CloseHcnNetwork {
    void operator()(void* network) const noexcept { (void)HcnCloseNetwork(network); }
};
struct CloseHcnEndpoint {
    void operator()(void* endpoint) const noexcept { (void)HcnCloseEndpoint(endpoint); }
};

using Service = Unique<traits::NullIsInvalid<SC_HANDLE, CloseServiceHandle>>;

struct Adapter {
    GUID id{};
    std::wstring mac;
};

// The work gets a thread of its own, and whoever waits for it can give up.
template <class Work>
auto Apart(Work work) {
    std::packaged_task<std::invoke_result_t<Work>()> task(std::move(work));
    auto result = task.get_future();
    std::thread(std::move(task)).detach();
    return result;
}

template <class T>
std::optional<T> Within(std::chrono::seconds limit, std::future<T>& work) {
    if (work.wait_for(limit) != std::future_status::ready) return {};
    return work.get();
}

// The service for shared connections (ipnathlp.dll) gives the network its addresses and names. HNS starts its server for
// names anew when a guest takes no address for a while. If a question for a name ends at that moment, both threads of the
// service wait for each other, HNS waits for them with its lock, and with HNS waits every program that has a network of
// Hyper-V. Only the end of the service helps. Windows starts it again when it is needed.
DWORD EndSharing() {
    const Service manager(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT | SC_MANAGER_ENUMERATE_SERVICE));
    if (!manager) return GetLastError();
    DWORD size = 0, count = 0, from = 0;
    (void)EnumServicesStatusExW(manager.get(), SC_ENUM_PROCESS_INFO, SERVICE_WIN32, SERVICE_ACTIVE, nullptr, 0, &size, &count, &from, nullptr);
    std::vector<ENUM_SERVICE_STATUS_PROCESSW> room(size / sizeof(ENUM_SERVICE_STATUS_PROCESSW) + 1);
    from = 0;
    if (!EnumServicesStatusExW(
            manager.get(), SC_ENUM_PROCESS_INFO, SERVICE_WIN32, SERVICE_ACTIVE, reinterpret_cast<BYTE*>(room.data()),
            static_cast<DWORD>(room.size() * sizeof room[0]), &size, &count, &from, nullptr))
        return GetLastError();
    const std::span services(room.data(), count);
    const auto sharing = std::ranges::find_if(services, [](const auto& one) { return _wcsicmp(one.lpServiceName, L"SharedAccess") == 0; });
    if (sharing == services.end()) return ERROR_SERVICE_NOT_ACTIVE;
    const DWORD id = sharing->ServiceStatusProcess.dwProcessId;
    // With little memory Windows puts many services into one process.
    if (std::ranges::count(services, id, [](const auto& one) { return one.ServiceStatusProcess.dwProcessId; }) != 1) return ERROR_SHARING_VIOLATION;
    EnablePrivilege(SE_DEBUG_NAME);
    const KernelHandle process(OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, id));
    if (!process || !TerminateProcess(process.get(), ERROR_TIMEOUT)) return GetLastError();
    return WaitForSingleObject(process.get(), 5000) == WAIT_OBJECT_0 ? ERROR_SUCCESS : ERROR_TIMEOUT;
}

std::wstring Digits(const GUID& id) {
    wchar_t text[40]{};
    StringFromGUID2(id, text, static_cast<int>(std::size(text)));
    return {text + 1, 36};  // without the braces
}

// A program that was ended by force left the endpoint of its machine behind.
void DeleteOld(const std::wstring& name) {
    wchar_t* answer = nullptr;
    const std::wstring query = std::format(LR"({{"SchemaVersion":{{"Major":2,"Minor":0}},"Filter":"{{\"Name\":\"{}\"}}"}})", name);
    const HRESULT hr = HcnEnumerateEndpoints(query.c_str(), &answer, nullptr);
    const std::unique_ptr<wchar_t, TaskMemory> owned(answer);
    if (FAILED(hr) || !answer) return;
    const auto all = Json::Parse(ToUtf8(answer));
    if (!all) return;
    for (const Json::Value& one : all->Items()) {
        GUID id{};
        if (const auto digits = one.String(); digits && SUCCEEDED(IIDFromString((L"{" + *digits + L"}").c_str(), &id))) (void)HcnDeleteEndpoint(id, nullptr);
    }
}

// `abandoned`: nobody waits for it any more.
Result<Adapter> Make(const std::wstring& mac, const std::atomic<bool>& abandoned) {
    HCN_NETWORK opened = nullptr;
    GUID id = kDefaultSwitch;
    HRESULT found = HcnOpenNetwork(id, &opened, nullptr);
    if (found == HCN_E_NETWORK_NOT_FOUND) {
        id = kOwn;
        found = HcnCreateNetwork(id, kOwnDocument, &opened, nullptr);
        if (found == HCN_E_NETWORK_ALREADY_EXISTS) found = HcnOpenNetwork(id, &opened, nullptr);
    }
    if (FAILED(found)) return Error(found);
    const std::unique_ptr<void, CloseHcnNetwork> network(opened);

    // The address belongs to one macOS only, which runs once at most.
    const std::wstring name = mac.empty() ? L"WSmacOS" : L"WSmacOS " + mac;
    if (!mac.empty()) DeleteOld(name);
    Adapter adapter;
    if (const HRESULT hr = CoCreateGuid(&adapter.id); FAILED(hr)) return Error(hr);
    const std::wstring document = std::format(kEndpoint, name, Digits(id), mac.empty() ? L"" : std::format(LR"("MacAddress":"{}",)", mac));
    HCN_ENDPOINT created = nullptr;
    if (const HRESULT hr = HcnCreateEndpoint(network.get(), adapter.id, document.c_str(), &created, nullptr); FAILED(hr)) return Error(hr);
    std::unique_ptr<void, CloseHcnEndpoint> endpoint(created);

    wchar_t* answer = nullptr;
    const HRESULT hr = HcnQueryEndpointProperties(endpoint.get(), L"{}", &answer, nullptr);
    const std::unique_ptr<wchar_t, TaskMemory> owned(answer);
    endpoint.reset();  // before it may be deleted
    auto properties = FAILED(hr) || !answer ? Result<Json::Value>(Error(hr)) : Json::Parse(ToUtf8(answer));
    if (!properties || abandoned) {
        (void)HcnDeleteEndpoint(adapter.id, nullptr);
        return Fail(properties ? std::wstring() : properties.error());
    }
    adapter.mac = properties->StringOr(L"MacAddress");
    return adapter;
}

}  // namespace

Result<> Network::Open() {
    Close();
    const auto abandoned = std::make_shared<std::atomic<bool>>(false);
    const auto begin = [&] { return Apart([mac = m_mac, abandoned] { return Make(mac, *abandoned); }); };
    auto work = begin();
    auto adapter = Within(kPatience, work);
    if (!adapter) {
        m_log(Text::Get(IDS_LOG_NETWORK_HANGS));
        const DWORD error = EndSharing();
        m_log(std::format(L"network: the service SharedAccess is ended ({})", error));
        if (error == ERROR_SUCCESS) adapter = Within(kPatience, work);
        if (adapter && !*adapter) adapter = Within(kPatience, work = begin());  // what hung may have failed by it
    }
    if (!adapter) {
        *abandoned = true;
        return Fail(Text::Get(IDS_ERR_NETWORK_SILENT));
    }
    if (!*adapter) return Fail(std::move(adapter->error()));
    m_id = (*adapter)->id;
    m_mac = (*adapter)->mac;
    m_endpoint = Digits(m_id);
    return {};
}

void Network::RemoveOwn() noexcept {
    auto work = Apart([] { return HcnDeleteNetwork(kOwn, nullptr); });
    (void)Within(kPatience, work);
}

void Network::Close() noexcept {
    if (m_endpoint.empty()) return;
    m_endpoint.clear();
    auto work = Apart([id = m_id] { return HcnDeleteEndpoint(id, nullptr); });
    if (!Within(kFarewell, work)) m_log(L"network: Windows does not answer, so it is left alone with the adapter");
}

}  // namespace WM::Vmm
