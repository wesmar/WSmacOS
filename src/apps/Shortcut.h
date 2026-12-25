// WSmacOS © 2026 Marek Wesołowski - wesmar
// A shortcut of Windows that opens an application of macOS, and starts macOS for it when it is off.
#pragma once
#include "apps/MacApps.h"

namespace WM::Apps {

// On the desktop, with the name and the icon of the application. An older one is replaced.
Result<> MakeShortcut(const App& app);
// All of them.
void RemoveShortcuts();
// Their icons are in the folder of the machine: that has moved.
void RepointShortcuts(const std::filesystem::path& from, const std::filesystem::path& to);

}  // namespace WM::Apps
