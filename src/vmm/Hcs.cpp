// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "vmm/Hcs.h"
#include "support/Text.h"
#include <format>

#pragma comment(lib, "computecore.lib")

namespace WM::Hcs {
namespace {

constexpr std::size_t kLoggedData = 400;  // a crash comes with a page of text
constexpr DWORD kTimeout = 60'000;  // an operation of a healthy service takes well under a second

void CloseOperation(HCS_OPERATION operation) noexcept { HcsCloseOperation(operation); }
using Operation = Unique<traits::NullIsInvalid<HCS_OPERATION, CloseOperation>>;

// Runs one HCS call and waits for its result, a JSON document or nothing. HCS explains failures in one, too.
template <class Call>
Result<> Perform(UINT what, Call&& call, std::string* answer = nullptr) {
    const Operation operation(HcsCreateOperation(nullptr, nullptr));
    if (!operation) return Fail(ErrorText(Text::Get(what), GetLastError()));
    HRESULT hr = call(operation.get());
    PWSTR document = nullptr;
    if (SUCCEEDED(hr)) hr = HcsWaitForOperationResult(operation.get(), kTimeout, &document);
    std::wstring detail;
    if (document) {
        if (answer) *answer = ToUtf8(document);
        if (const auto json = Json::Parse(ToUtf8(document))) detail = json->StringOr(L"ErrorMessage");
        LocalFree(document);
    }
    if (SUCCEEDED(hr)) return {};
    std::wstring message = ErrorText(Text::Get(what), static_cast<unsigned long>(hr));
    if (!detail.empty()) message += L"\n" + detail;
    return Fail(std::move(message));
}

}  // namespace

FileAccess::~FileAccess() {
    for (const std::wstring& path : m_paths) (void)HcsRevokeVmAccess(m_id.c_str(), path.c_str());
}

Result<> FileAccess::Grant(const std::wstring& path) {
    const HRESULT hr = HcsGrantVmAccess(m_id.c_str(), path.c_str());
    if (FAILED(hr)) return Fail(ErrorText(Text::Format(IDS_ERR_GRANT, path), static_cast<unsigned long>(hr)));
    m_paths.push_back(path);
    return {};
}

Result<> System::Create(const std::wstring& id, const Json::Value& configuration) {
    const std::wstring text = FromUtf8(Json::Write(configuration));
    return Perform(IDS_ERR_VM_CREATE, [&](HCS_OPERATION operation) {
        return HcsCreateComputeSystem(id.c_str(), text.c_str(), operation, nullptr, &m_system);
    });
}

Result<> System::Watch(HANDLE exited, LogFn log, CrashFn crashed) {
    m_exited = exited;
    m_log = std::move(log);
    m_crashed = std::move(crashed);
    const HRESULT hr = HcsSetComputeSystemCallback(m_system, HcsEventOptionNone, this, OnEvent);
    if (FAILED(hr)) return Fail(ErrorText(Text::Get(IDS_ERR_VM_CREATE), static_cast<unsigned long>(hr)));
    return {};
}

void CALLBACK System::OnEvent(HCS_EVENT* event, void* context) {
    auto& self = *static_cast<System*>(context);
    const std::wstring_view data = event->EventData ? event->EventData : L"";
    if (self.m_log) self.m_log(std::format(L"HCS event 0x{:X} {}", static_cast<std::uint32_t>(event->Type), data.substr(0, kLoggedData)));
    if (event->Type == HcsEventSystemExited) self.m_restarted = data.contains(L"\"StoppedOnReset\"");
    if (event->Type == HcsEventSystemCrashInitiated && self.m_crashed)
        if (const auto report = Json::Parse(ToUtf8(data))) {
            std::vector<std::uint64_t> parameters;
            for (const Json::Value& one : (*report)[L"CrashParameters"].Items()) parameters.push_back(one.UInt().value_or(0));
            self.m_crashed(parameters, report->StringOr(L"CrashLog"));
        }
    if (event->Type == HcsEventSystemExited || event->Type == HcsEventServiceDisconnect) SetEvent(self.m_exited);
}

Result<> System::Start() {
    return Perform(IDS_ERR_VM_START, [&](HCS_OPERATION operation) { return HcsStartComputeSystem(m_system, operation, nullptr); });
}

Result<> System::Pause() {
    return Perform(IDS_ERR_VM_PAUSE, [&](HCS_OPERATION operation) { return HcsPauseComputeSystem(m_system, operation, nullptr); });
}

Result<> System::Resume() {
    return Perform(IDS_ERR_VM_PAUSE, [&](HCS_OPERATION operation) { return HcsResumeComputeSystem(m_system, operation, nullptr); });
}

Result<> System::Terminate() {
    return Perform(IDS_ERR_VM_STOP, [&](HCS_OPERATION operation) { return HcsTerminateComputeSystem(m_system, operation, nullptr); });
}

void System::Close() noexcept {
    if (m_system) HcsCloseComputeSystem(std::exchange(m_system, nullptr));
}

void EndOrphan(const std::wstring& id, DWORD patience, const LogFn& log) {
    HCS_SYSTEM system = nullptr;
    if (id.empty() || !LoadLibraryExW(L"computecore.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32) ||
        FAILED(HcsOpenComputeSystem(id.c_str(), GENERIC_ALL, &system)))
        return;
    const ULONGLONG begin = GetTickCount64();
    // Hyper-V ends it by itself when nobody has a handle, but whoever waits for that has one.
    const auto ended = Perform(IDS_ERR_VM_STOP, [&](HCS_OPERATION operation) { return HcsTerminateComputeSystem(system, operation, nullptr); });
    const HRESULT hr = HcsWaitForComputeSystemExit(system, patience, nullptr);
    HcsCloseComputeSystem(system);
    log(std::format(
        L"Virtual machine {} of an earlier run {} after {} ms{}", id, SUCCEEDED(hr) ? L"ended" : L"is still there", GetTickCount64() - begin,
        ended ? L"" : L": " + ended.error()));
}

}  // namespace WM::Hcs
