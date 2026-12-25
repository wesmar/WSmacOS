// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "vmm/Network.h"
#include "support/Json.h"
#include "support/Text.h"
#include <computenetwork.h>
#include <objbase.h>
#include <format>
#include <iterator>
#include <memory>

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

}  // namespace

Result<> Network::Open() {
    Close();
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
    const std::wstring name = m_mac.empty() ? L"WSmacOS" : L"WSmacOS " + m_mac;
    if (!m_mac.empty()) DeleteOld(name);
    if (const HRESULT hr = CoCreateGuid(&m_id); FAILED(hr)) return Error(hr);
    const std::wstring document = std::format(kEndpoint, name, Digits(id), m_mac.empty() ? L"" : std::format(LR"("MacAddress":"{}",)", m_mac));
    HCN_ENDPOINT created = nullptr;
    if (const HRESULT hr = HcnCreateEndpoint(network.get(), m_id, document.c_str(), &created, nullptr); FAILED(hr))
        return Error(hr);
    std::unique_ptr<void, CloseHcnEndpoint> endpoint(created);
    m_endpoint = Digits(m_id);

    wchar_t* answer = nullptr;
    const HRESULT hr = HcnQueryEndpointProperties(endpoint.get(), L"{}", &answer, nullptr);
    const std::unique_ptr<wchar_t, TaskMemory> owned(answer);
    endpoint.reset();  // before Close() may delete the endpoint
    if (FAILED(hr) || !answer) {
        Close();
        return Error(hr);
    }
    const auto properties = Json::Parse(ToUtf8(answer));
    if (!properties) {
        Close();
        return Fail(properties.error());
    }
    m_mac = properties->StringOr(L"MacAddress");
    return {};
}

void Network::RemoveOwn() noexcept { (void)HcnDeleteNetwork(kOwn, nullptr); }

void Network::Close() noexcept {
    if (m_endpoint.empty()) return;
    (void)HcnDeleteEndpoint(m_id, nullptr);
    m_endpoint.clear();
}

}  // namespace WM::Vmm
