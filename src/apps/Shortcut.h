// WSmacOS © 2026 Marek Wesołowski - wesmar
// A shortcut of Windows that opens an application of macOS, and starts macOS for it when it is off.
#pragma once
#include "apps/MacApps.h"

namespace WM::Apps {

// On the desktop, with the name and the icon of the application. An older one is replaced.
Result<> MakeShortcut(const App& app);
// Its icon as a file for Windows, made when it is not there; empty: it has none.
[[nodiscard]] std::filesystem::path IconFile(const App& app);
// What Windows knows its windows, its shortcut and its button in the taskbar by.
[[nodiscard]] std::wstring TaskbarId(std::wstring_view app);
// Tells Windows the name and the icon behind TaskbarId, which it returns: a notification stands under both.
std::wstring Introduce(const App& app);
// The applications of macOS in the Start menu, in a folder of their own: there Windows finds them by their names, and each
// one can be pinned. Yes, as long as the person has not said no.
[[nodiscard]] bool InStart();
void SetInStart(bool wanted);
// Makes the folder hold these and no others, or nothing where that is not wanted. What is right already is left alone.
void ListInStart(const std::vector<App>& apps);
// All of them, also those that the person has pinned, and what Introduce has left.
void RemoveShortcuts();
// Their icons are in the folder of the machine: that has moved.
void RepointShortcuts(const std::filesystem::path& from, const std::filesystem::path& to);

}  // namespace WM::Apps
