// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "app/SetupActions.h"
#include "apps/FileTypes.h"
#include "apps/Shortcut.h"
#include "apps/Thumbnails.h"
#include "gui/Dialogs.h"
#include "gui/MainWindow.h"
#include "setup/AtLogon.h"
#include "setup/Removal.h"
#include "support/Common.h"
#include "support/Handle.h"
#include "support/Text.h"
#include "vmm/MachineProcess.h"
#include "vmm/Network.h"
#include "vmm/Store.h"
#include <Windows.h>
#include <TlHelp32.h>
#include <UserEnv.h>
#include <WtsApi32.h>
#include <objbase.h>
#include <sddl.h>
#include <algorithm>
#include <filesystem>
#include <format>
#include <string>
#include <vector>

#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "userenv.lib")
#pragma comment(lib, "wtsapi32.lib")

namespace WM::SetupActions {
namespace {

constexpr int kOk = 0, kFailed = 1, kUsage = 2, kUnavailable = 3;  // as those of the command line
constexpr DWORD kPatience = 10'000;  // ms, for windows that close

struct Copy {
    DWORD session = 0;
    KernelHandle process;
};

// The other processes of this very file. A copy at another place does not hold it and is left alone.
std::vector<Copy> Copies() {
    std::vector<Copy> copies;
    const std::wstring self = ModulePath();
    const std::wstring name = std::filesystem::path(self).filename();
    const FileHandle snapshot(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    PROCESSENTRY32W entry{.dwSize = sizeof entry};
    for (BOOL more = snapshot && Process32FirstW(snapshot.get(), &entry); more; more = Process32NextW(snapshot.get(), &entry)) {
        if (entry.th32ProcessID == GetCurrentProcessId() || _wcsicmp(entry.szExeFile, name.c_str()) != 0) continue;
        Copy copy{.process = KernelHandle(OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE | PROCESS_QUERY_INFORMATION, FALSE, entry.th32ProcessID))};
        std::wstring image(32768, L'\0');
        DWORD length = static_cast<DWORD>(image.size());
        if (!copy.process || !QueryFullProcessImageNameW(copy.process.get(), 0, image.data(), &length) || _wcsicmp(image.c_str(), self.c_str()) != 0 ||
            !ProcessIdToSessionId(entry.th32ProcessID, &copy.session))
            continue;
        copies.push_back(std::move(copy));
    }
    return copies;
}

// The rights and the session of a process that runs already.
KernelHandle TokenOf(const Copy& copy) {
    KernelHandle token, own;
    if (OpenProcessToken(copy.process.get(), TOKEN_DUPLICATE | TOKEN_QUERY, token.put()))
        DuplicateTokenEx(token.get(), TOKEN_ALL_ACCESS, nullptr, SecurityImpersonation, TokenPrimary, own.put());
    return own;
}

// Those of a person who is signed in, with full rights where UAC filtered them; an active session comes first.
KernelHandle TokenOf(PSID person) {
    WTS_SESSION_INFOW* sessions = nullptr;
    DWORD count = 0;
    if (!WTSEnumerateSessionsW(WTS_CURRENT_SERVER_HANDLE, 0, 1, &sessions, &count)) return {};
    const ScopeExit free([sessions] { WTSFreeMemory(sessions); });
    std::ranges::stable_partition(sessions, sessions + count, [](const WTS_SESSION_INFOW& session) { return session.State == WTSActive; });
    for (DWORD i = 0; i < count; ++i) {
        KernelHandle token;
        alignas(TOKEN_USER) std::byte user[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
        DWORD size = 0;
        if (!WTSQueryUserToken(sessions[i].SessionId, token.put()) || !GetTokenInformation(token.get(), TokenUser, user, sizeof user, &size) ||
            !EqualSid(reinterpret_cast<const TOKEN_USER*>(user)->User.Sid, person))
            continue;
        TOKEN_LINKED_TOKEN full{};
        if (TOKEN_ELEVATION_TYPE type{}; GetTokenInformation(token.get(), TokenElevationType, &type, sizeof type, &size) && type == TokenElevationTypeLimited &&
                                         GetTokenInformation(token.get(), TokenLinkedToken, &full, sizeof full, &size))
            token.reset(full.LinkedToken);
        return token;
    }
    return {};
}

// "WSmacOS.exe msi <action>" with that token; its exit code, or an error of Windows, which the log of Setup shows.
int RunWith(const KernelHandle& token, std::wstring_view action) {
    if (!token) return ERROR_NO_TOKEN;
    void* environment = nullptr;
    if (!CreateEnvironmentBlock(&environment, token.get(), FALSE)) environment = nullptr;
    const ScopeExit free([environment] { if (environment) DestroyEnvironmentBlock(environment); });
    std::wstring desktop = L"winsta0\\default";
    STARTUPINFOW startup{.cb = sizeof startup, .lpDesktop = desktop.data()};
    PROCESS_INFORMATION started{};
    const std::wstring self = ModulePath();
    std::wstring line = std::format(L"\"{}\" msi {}", self, action);
    if (!CreateProcessAsUserW(token.get(), self.c_str(), line.data(), nullptr, nullptr, FALSE, CREATE_UNICODE_ENVIRONMENT | CREATE_NO_WINDOW, environment,
                              std::filesystem::path(self).root_path().c_str(), &startup, &started))
        return static_cast<int>(GetLastError());
    CloseHandle(started.hThread);
    const KernelHandle process(started.hProcess);
    WaitForSingleObject(process.get(), INFINITE);
    DWORD code = kFailed;
    GetExitCodeProcess(process.get(), &code);
    return static_cast<int>(code);
}

int CloseAll() {
    const std::vector<Copy> copies = Copies();
    std::vector<DWORD> asked;
    for (const Copy& copy : copies) {
        if (std::ranges::contains(asked, copy.session)) continue;
        asked.push_back(copy.session);
        if (const int code = RunWith(TokenOf(copy), L"close-mine"); code != kOk) return code;
    }
    // Windows are gone by now, or have a question open; a command has nothing to talk to any more.
    const ULONGLONG until = GetTickCount64() + kPatience;
    for (const Copy& copy : copies) {
        const ULONGLONG now = GetTickCount64();
        if (WaitForSingleObject(copy.process.get(), now < until ? static_cast<DWORD>(until - now) : 0) == WAIT_OBJECT_0) continue;
        if (!TerminateProcess(copy.process.get(), ERROR_PROCESS_ABORTED) || WaitForSingleObject(copy.process.get(), kPatience) != WAIT_OBJECT_0) return kFailed;
    }
    Apps::LetGoOfPictures();
    return kOk;
}

int CloseMine() {
    if (Vmm::MachineProcess machine; machine.Find([] {}) && machine.own()) {  // of a copy of the program elsewhere: not in the way
        if (!Vmm::Store::Load().installed()) return kFailed;  // an installation is not thrown away
        if (!Vmm::TurnOff(false)) return kFailed;
    }
    Ui::MainWindow::CloseOpenWindow();
    return kOk;
}

// Windows' own list of programs asks nothing before it removes one.
bool KeepsMacOS(const std::filesystem::path& folder, std::uint64_t bytes) {
    Text::UseSaved();
    Ui::DialogSpec spec;
    spec.heading = Text::Get(IDS_KEEP_HEADING);
    spec.message = Text::Format(IDS_KEEP_MESSAGE, FormatBytes(bytes), folder.wstring());
    spec.ok = Text::Get(IDS_KEEP_OK);
    spec.extra = Text::Get(IDS_REMOVE_OK);
    spec.cancelButton = false;
    return Ui::RunDialog(nullptr, spec).button != 2;
}

int RemoveMine(std::wstring_view choice) {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);  // for the question, and for the shortcuts
    const ScopeExit end([com] { if (SUCCEEDED(com)) CoUninitialize(); });
    const std::filesystem::path folder = Vmm::Store::Load().folder();
    const std::uint64_t bytes = Setup::Removable(folder);
    const bool all = choice == L"--all" || !bytes || (choice == L"--ask" && !KeepsMacOS(folder, bytes));
    const bool removed = !all || Setup::Remove(folder);
    Apps::ForgetFiles();
    Apps::RemoveShortcuts();  // they open this program; those in the Start menu come back with the next one
    if (all && removed) Setup::ForgetUser();  // a macOS that stays is found by its settings later
    return removed ? kOk : kFailed;
}

int RemoveOf(const wchar_t* person, std::wstring_view choice) {
    PSID sid = nullptr;
    if (!ConvertStringSidToSidW(person, &sid)) return kUsage;
    const ScopeExit free([sid] { LocalFree(sid); });
    EnablePrivilege(SE_TCB_NAME);  // WTSQueryUserToken
    return RunWith(TokenOf(sid), std::format(L"remove-mine {}", choice));
}

}  // namespace

int Run(int argc, wchar_t** argv) {
    const std::vector<std::wstring_view> arguments(argv + 2, argv + argc);
    const auto choice = [&](std::size_t at) { return arguments.size() > at ? arguments[at] : std::wstring_view(); };
    if (arguments.empty()) return kUsage;
    if (arguments[0] == L"close-mine") return CloseMine();
    if (arguments[0] == L"remove-mine") return RemoveMine(choice(1));
    if (!IsElevated()) return kUnavailable;
    EnablePrivilege(SE_ASSIGNPRIMARYTOKEN_NAME);
    EnablePrivilege(SE_INCREASE_QUOTA_NAME);
    if (arguments[0] == L"close") return CloseAll();
    if (arguments[0] == L"remove" && arguments.size() > 1) {
        Vmm::Network::RemoveOwn();
        const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const ScopeExit end([com] { if (SUCCEEDED(com)) CoUninitialize(); });
        Setup::AtLogon::ForgetAll();
        return RemoveOf(argv[3], choice(2));
    }
    return kUsage;
}

}  // namespace WM::SetupActions
