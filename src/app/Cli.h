// WSmacOS © 2026 Marek Wesołowski - wesmar
// Command-line mode: any argument on the command line selects it. Always English (scripts parse it).
#pragma once
#include <string>

namespace WM::Cli {

// Exit codes (documented in --help). kAgain, only of "start" and only for the window: macOS lost the graphics card and the
// person wants it back, which takes a new process; kAgainSetting names the application to open then.
enum Exit : int { kOk = 0, kFailed = 1, kUsage = 2, kUnavailable = 3, kAgain = 4 };
inline constexpr wchar_t kAgainSetting[] = L"MachineReopen";

int Run(int argc, wchar_t** argv);
// In front of a command, from the window: what it says is in the language of the window.
inline constexpr wchar_t kForWindow[] = L"--for-window";

}  // namespace WM::Cli
