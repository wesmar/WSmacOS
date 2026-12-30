// WSmacOS © 2026 Marek Wesołowski - wesmar
// WSmacOS - entry point. No arguments: graphical interface. Any argument: command line.
#include "app/Cli.h"
#include "app/SetupActions.h"
#include "gpu/Library.h"
#include "gui/MainWindow.h"
#include "support/Common.h"
#include "support/Config.h"
#include "support/Text.h"
#include <Windows.h>
#include <CommCtrl.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <filesystem>
#include <memory>
#include <string_view>
#include <vector>

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "user32.lib")

namespace {

struct ArgvDeleter {
    void operator()(wchar_t** argv) const noexcept { LocalFree(argv); }
};

class ComApartment {
public:
    ComApartment() noexcept : m_hr(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE)) {}
    ComApartment(const ComApartment&) = delete;
    ComApartment& operator=(const ComApartment&) = delete;
    ~ComApartment() { if (SUCCEEDED(m_hr)) CoUninitialize(); }

private:
    HRESULT m_hr;
};

// The GUI needs administrator rights to create virtual machines; the
// manifest stays asInvoker so the command line can report a missing elevation instead of a UAC prompt
// in a script.
int RelaunchElevated() {
    const std::wstring self = WM::ModulePath();
    SHELLEXECUTEINFOW info{sizeof info};
    info.fMask = SEE_MASK_NOASYNC;
    info.lpVerb = L"runas";
    info.lpFile = self.c_str();
    info.lpParameters = PathGetArgsW(GetCommandLineW());
    info.nShow = SW_SHOWNORMAL;
    if (ShellExecuteExW(&info)) return 0;
    if (GetLastError() != ERROR_CANCELLED)
        MessageBoxW(nullptr, WM::ErrorText(WM::Text::Get(IDS_ERR_ELEVATE), GetLastError()).c_str(), WM::Config::kAppTitle,
                    MB_OK | MB_ICONERROR);
    return 1;
}

// The window neither keeps the prompt it was started from waiting, nor the console that a Windows older than 11 24H2
// opens for it. True: another process shows the window.
bool LeaveConsole() {
    DWORD others[2];
    if (GetConsoleProcessList(others, 2) > 1) {
        STARTUPINFOW startup{.cb = sizeof startup};
        PROCESS_INFORMATION process{};
        std::wstring line = GetCommandLineW();
        if (CreateProcessW(WM::ModulePath().c_str(), line.data(), nullptr, nullptr, FALSE, DETACHED_PROCESS, nullptr, nullptr, &startup, &process)) {
            CloseHandle(process.hThread);
            CloseHandle(process.hProcess);
            return true;
        }
    }
    FreeConsole();
    return false;
}

}  // namespace

int WINAPI wWinMain(_In_ HINSTANCE instance, _In_opt_ HINSTANCE, _In_ LPWSTR, _In_ int showCommand) {
    // Hardening: DLLs only from System32 (no planting next to the executable or in the working directory).
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
    HeapSetInformation(nullptr, HeapEnableTerminationOnCorruption, nullptr, 0);
    // No loader message boxes: a failure is reported through the exit code and the log.
    SetErrorMode(SetErrorMode(0) | SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX);

    int argc = 0;
    const std::unique_ptr<wchar_t*, ArgvDeleter> argv(CommandLineToArgvW(GetCommandLineW(), &argc));
    // "install-app --window <file> ...": a double click on a file, see apps/FileTypes.h.
    // "open-app --window <id>": a shortcut to an app of macOS that has to start macOS, see app/Cli.cpp.
    std::vector<std::filesystem::path> files;
    // "start --in-background": the task of setup/AtLogon.h.
    std::optional<std::wstring> open;
    const auto starts = [&](std::wstring_view command) {
        return argv && argc > 3 && argv.get()[1] == command && argv.get()[2] == std::wstring_view(L"--window");
    };
    if (starts(L"install-app")) files.assign(argv.get() + 3, argv.get() + argc);
    else if (starts(L"open-app")) open = argv.get()[3];
    else if (
        argv && argc == 3 && argv.get()[1] == std::wstring_view(WM::Setup::AtLogon::kStart) && argv.get()[2] == std::wstring_view(WM::Setup::AtLogon::kOption))
        open.emplace();
    else if (argv && argc > 2 && argv.get()[1] == std::wstring_view(WM::Gpu::kCompileCommand)) return WM::Gpu::CompileShader();
    else if (argv && argc > 2 && argv.get()[1] == std::wstring_view(L"msi")) return WM::SetupActions::Run(argc, argv.get());
    else if (argv && argc > 1) return WM::Cli::Run(argc, argv.get());

    if (LeaveConsole()) return 0;
    if (!files.empty() && WM::Ui::MainWindow::TellOpenWindow(WM::Ui::MainWindow::Tell::Offer, {files.begin(), files.end()})) return 0;
    if (open && !open->empty() && WM::Ui::MainWindow::TellOpenWindow(WM::Ui::MainWindow::Tell::Open, {*open})) return 0;
    WM::Text::UseSaved();  // Windows language unless the user picked one
    if (!WM::IsElevated() && WM::CanElevate()) return RelaunchElevated();
    const ComApartment com;  // file dialogs
    const INITCOMMONCONTROLSEX controls{sizeof controls, ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&controls);
    WM::Ui::MainWindow window(instance);
    const auto created = window.Create(showCommand, open);
    if (!created) {
        MessageBoxW(nullptr, WM::Text::Format(IDS_ERR_WINDOW, created.error()).c_str(), WM::Config::kAppTitle, MB_OK | MB_ICONERROR);
        return 1;
    }
    if (!*created) return 0;  // the open window was brought forward
    window.Offer(std::move(files));
    return window.Run();
}
