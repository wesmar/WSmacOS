// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "bridges/DriveLetter.h"
#include "support/Handle.h"
#include "support/Settings.h"
#include <WinSock2.h>
#include <WS2tcpip.h>
#include <Windows.h>
#include <Dbt.h>
#include <iphlpapi.h>
#include <ShlObj.h>
#include <lm.h>
#include <cwctype>
#include <format>
#include <iterator>
#include <thread>
#include <vector>

#pragma comment(lib, "iphlpapi.lib")
#pragma comment(lib, "netapi32.lib")
#pragma comment(lib, "ws2_32.lib")

namespace WM::Bridges {
namespace {

constexpr wchar_t kLast[] = L"DriveLetter";   // is taken again when it is free
constexpr wchar_t kMapped[] = L"DriveShare";  // while it is there
constexpr wchar_t kLabels[] = LR"(Software\Microsoft\Windows\CurrentVersion\Explorer\MountPoints2\)";

// Explorer's token. Empty when Explorer belongs to somebody else, or to this session (a computer without UAC).
KernelHandle DesktopToken() {
    DWORD process_id = 0;
    const HWND shell = GetShellWindow();
    if (!shell || !GetWindowThreadProcessId(shell, &process_id)) return {};
    const KernelHandle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process_id));
    KernelHandle token, own, copy;
    if (!process || !OpenProcessToken(process.get(), TOKEN_DUPLICATE | TOKEN_QUERY, token.put()) || !SameUser(token.get()) ||
        !OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, own.put()))
        return {};
    TOKEN_STATISTICS theirs{}, ours{};
    DWORD size = 0;
    if (!GetTokenInformation(token.get(), TokenStatistics, &theirs, sizeof theirs, &size) ||
        !GetTokenInformation(own.get(), TokenStatistics, &ours, sizeof ours, &size) ||
        (theirs.AuthenticationId.LowPart == ours.AuthenticationId.LowPart && theirs.AuthenticationId.HighPart == ours.AuthenticationId.HighPart) ||
        !DuplicateTokenEx(token.get(), TOKEN_IMPERSONATE | TOKEN_QUERY, nullptr, SecurityImpersonation, TokenImpersonation, copy.put()))
        return {};
    return copy;
}

// This thread belongs to the desktop's session while it lives; does nothing without a token.
class AsDesktop {
public:
    explicit AsDesktop(const KernelHandle& token) : m_on(token && SetThreadToken(nullptr, token.get())) {}
    ~AsDesktop() { if (m_on) RevertToSelf(); }
    AsDesktop(const AsDesktop&) = delete;
    AsDesktop& operator=(const AsDesktop&) = delete;

private:
    bool m_on;
};

DWORD Bit(std::wstring_view letter) { return 1u << (std::towupper(letter[0]) - L'A'); }

// Ends the connections to a server that is gone. Windows waits up to a minute for its answer to what was being written, and
// so do the program that writes and whoever wants to remove the drive. Without the connection a removal is done at once; but
// it has to be under way by then, in both sessions, or Windows spends the minute on a new connection.
void Hang(const std::wstring& remote) {
    IN_ADDR server{};
    const std::wstring host = remote.size() > 2 ? remote.substr(2, remote.find(L'\\', 2) - 2) : std::wstring();
    if (InetPtonW(AF_INET, host.c_str(), &server) != 1) return;
    std::vector<BYTE> buffer;
    ULONG size = 0, error = ERROR_INSUFFICIENT_BUFFER;
    while (error == ERROR_INSUFFICIENT_BUFFER) {
        buffer.resize(size);
        error = GetTcpTable(reinterpret_cast<MIB_TCPTABLE*>(buffer.data()), &size, FALSE);
    }
    if (error != NO_ERROR) return;
    const auto* table = reinterpret_cast<const MIB_TCPTABLE*>(buffer.data());
    for (DWORD i = 0; i < table->dwNumEntries; ++i)
        if (MIB_TCPROW row = table->table[i]; row.dwRemoteAddr == server.s_addr && row.dwRemotePort == htons(445)) {
            row.State = MIB_TCP_STATE_DELETE_TCB;
            SetTcpEntry(&row);
        }
}

// Removes the drives of `remote` in this session. Returns the letters that are taken here.
DWORD Clear(const std::wstring& remote) {
    DWORD taken = 0;
    USE_INFO_0* uses = nullptr;
    DWORD count = 0, total = 0;
    if (NetUseEnum(nullptr, 0, reinterpret_cast<LPBYTE*>(&uses), MAX_PREFERRED_LENGTH, &count, &total, nullptr) == NERR_Success)
        for (DWORD i = 0; i < count; ++i) {
            if (uses[i].ui0_remote && !remote.empty() && _wcsicmp(uses[i].ui0_remote, remote.c_str()) == 0) {
                NetUseDel(nullptr, uses[i].ui0_local && *uses[i].ui0_local ? uses[i].ui0_local : uses[i].ui0_remote, USE_LOTS_OF_FORCE);
                continue;
            }
            if (uses[i].ui0_local && std::iswalpha(uses[i].ui0_local[0]) && uses[i].ui0_local[1] == L':') taken |= Bit(uses[i].ui0_local);
        }
    if (uses) NetApiBufferFree(uses);
    return taken | GetLogicalDrives();
}

std::wstring FreeLetter(DWORD taken) {
    const std::wstring last = Settings::Read(kLast);
    if (last.size() == 2 && last[0] >= L'D' && last[0] <= L'Z' && !(taken & Bit(last))) return last;
    for (wchar_t c = L'Z'; c >= L'D'; --c)
        if (const std::wstring letter{c, L':'}; !(taken & Bit(letter))) return letter;
    return {};
}

DWORD Use(std::wstring letter, std::wstring remote, std::wstring user, std::wstring& password) {
    // Over TCP only: Windows tries QUIC, too, when a server does not answer, and gives each try 10 seconds.
    struct {
        USE_OPTION_TRANSPORT_PARAMETERS head;
        TRANSPORT_INFO transport;
    } options{{USE_OPTION_TRANSPORT_PARAMS, sizeof options, 0}, {.Type = UseTransportType_Wsk}};
    USE_INFO_5 use{};
    use.ui5_use_options_length = sizeof options;
    use.ui5_use_options = reinterpret_cast<PBYTE>(&options);
    USE_INFO_2& basic = use.ui4_ui3.ui3_ui2;
    basic.ui2_local = letter.data();
    basic.ui2_remote = remote.data();
    basic.ui2_password = password.data();
    basic.ui2_asg_type = USE_DISKDEV;
    basic.ui2_username = user.data();
    DWORD error = NetUseAdd(nullptr, 5, reinterpret_cast<LPBYTE>(&use), nullptr);
    // An older Windows does not know the choice.
    if (error == ERROR_INVALID_LEVEL || error == ERROR_INVALID_PARAMETER) error = NetUseAdd(nullptr, 2, reinterpret_cast<LPBYTE>(&basic), nullptr);
    // Beside the rest of an earlier connection it says yes and there is no drive.
    wchar_t device[MAX_PATH];
    if (error != NERR_Success || QueryDosDeviceW(letter.c_str(), device, MAX_PATH) || GetLastError() != ERROR_FILE_NOT_FOUND) return error;
    Clear(remote);
    return ERROR_NOT_CONNECTED;
}

// NetUseAdd tells nobody. Explorer hears of drives by this message.
void Tell(bool there, const std::wstring& letter) {
    DEV_BROADCAST_VOLUME volume{sizeof volume, DBT_DEVTYP_VOLUME, 0, Bit(letter), DBTF_NET};
    DWORD to = BSM_APPLICATIONS;
    BroadcastSystemMessageW(
        BSF_FORCEIFHUNG | BSF_NOHANG | BSF_NOTIMEOUTIFNOTHUNG, &to, WM_DEVICECHANGE, there ? DBT_DEVICEARRIVAL : DBT_DEVICEREMOVECOMPLETE,
        reinterpret_cast<LPARAM>(&volume));
    SHChangeNotify(there ? SHCNE_DRIVEADD : SHCNE_DRIVEREMOVED, SHCNF_PATHW | SHCNF_FLUSHNOWAIT, (letter + L"\\").c_str(), nullptr);
}

// Where Explorer keeps the name of the drive.
std::wstring LabelKey(std::wstring remote) {
    for (wchar_t& c : remote)
        if (c == L'\\') c = L'#';
    return kLabels + remote;
}

}  // namespace

void DriveLetter::Remove(DWORD patience) {
    const std::wstring remote = Settings::Read(kMapped);
    if (remote.empty()) return;
    std::jthread here([&] { Clear(remote); }), there([&] {
        const AsDesktop as(DesktopToken());
        Clear(remote);
    });
    const HANDLE both[]{here.native_handle(), there.native_handle()};
    for (; WaitForMultipleObjects(static_cast<DWORD>(std::size(both)), both, TRUE, patience) == WAIT_TIMEOUT; patience = kGoneMs) Hang(remote);
    here.join();
    there.join();
    Hang(remote);  // Windows would keep it for a while, and macOS count us among those who use its files
    RegDeleteTreeW(HKEY_CURRENT_USER, LabelKey(remote).c_str());
    Settings::Write(kMapped, {});
}

Result<DriveLetter> DriveLetter::Map(const std::wstring& remote, const std::wstring& user, std::wstring password, const std::wstring& label) {
    Forget();
    const KernelHandle desktop = DesktopToken();
    DWORD taken = Clear(remote);
    DWORD error = ERROR_NO_MORE_DEVICES;
    std::wstring letter;
    {
        const AsDesktop as(desktop);
        taken |= Clear(remote);
        letter = FreeLetter(taken);
        if (!letter.empty()) {
            Settings::Write(kMapped, remote);
            error = Use(letter, remote, user, password);
        }
    }
    // Where Windows links the two sessions (EnableLinkedConnections) it is here already.
    if (error == NERR_Success && desktop) (void)Use(letter, remote, user, password);
    SecureZeroMemory(password.data(), password.size() * sizeof(wchar_t));
    if (error != NERR_Success) {
        Settings::Write(kMapped, {});
        return Fail(ErrorText(remote, error));
    }
    Settings::Write(kLast, letter);
    RegSetKeyValueW(
        HKEY_CURRENT_USER, LabelKey(remote).c_str(), L"_LabelFromReg", REG_SZ, label.c_str(), static_cast<DWORD>((label.size() + 1) * sizeof(wchar_t)));
    Tell(true, letter);
    return DriveLetter(letter);
}

DriveLetter::~DriveLetter() {
    if (m_letter.empty()) return;
    Remove(m_patience);
    Tell(false, m_letter);
}

}  // namespace WM::Bridges
