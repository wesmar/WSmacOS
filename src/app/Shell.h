// WSmacOS © 2026 Marek Wesołowski - wesmar
// "WSmacOS.exe shell": a program of macOS in this console, with its input, output and exit code.
#pragma once
#include "support/Common.h"
#include <string>

namespace WM::Cli {

// `line` empty: a shell to type in. The exit code of what ran.
Result<int> RunShell(std::wstring line, bool root);

}  // namespace WM::Cli
