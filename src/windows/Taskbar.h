// WSmacOS © 2026 Marek Wesołowski - wesmar
// The place of a program of macOS in the taskbar of Windows.
#pragma once
#include "support/Handle.h"
#include <filesystem>
#include <string>

namespace WM::Windows {

using IconHandle = Unique<traits::NullIsInvalid<HICON, [](HICON icon) { DestroyIcon(icon); }>>;

struct Dressed {
    std::wstring name;            // as macOS shows it, or the identifier
    std::filesystem::path icon;   // a PNG file; may be empty
    IconHandle big, little;       // live as long as the window
};

// Gives the window the icon of this application, by its identifier, and a button of its own in the taskbar, which can be
// pinned and then opens the application. `name`: for one that is not on the list yet; `machine`: its folder.
Dressed Dress(HWND window, const std::wstring& app, const std::wstring& name, const std::filesystem::path& machine);

// For a window that has got an owner, or has lost it: Windows looks at that only when a window is new.
void ShowInTaskbar(HWND window, bool shown);

}  // namespace WM::Windows
