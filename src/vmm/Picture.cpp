// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "vmm/Picture.h"
#include <string_view>

namespace WM::Vmm {
HWND FindPicture(DWORD process) {
    struct Search {
        DWORD process;
        HWND found = nullptr;
    } search{process};
    if (process) EnumWindows([](HWND window, LPARAM context) -> BOOL {
        Search& search = *reinterpret_cast<Search*>(context);
        DWORD owner = 0;
        GetWindowThreadProcessId(window, &owner);
        if (owner != search.process || GetWindow(window, GW_OWNER)) return TRUE;
        wchar_t name[16]{};  // the library's windows are made by SDL
        if (std::wstring_view(name, static_cast<std::size_t>(GetClassNameW(window, name, 16))) != L"SDL_app") return TRUE;
        search.found = window;
        return FALSE;
    }, reinterpret_cast<LPARAM>(&search));
    return search.found;
}

bool ShowPicture(DWORD process) {
    const HWND window = FindPicture(process);
    if (!window) return false;
    ShowWindow(window, IsIconic(window) ? SW_RESTORE : SW_SHOW);
    return SetForegroundWindow(window), true;
}

bool HidePicture(DWORD process) {
    const HWND window = FindPicture(process);
    return window && (ShowWindow(window, SW_HIDE), true);
}

bool ReturnPicture(DWORD process) {
    const HWND window = FindPicture(process);
    return window && (ShowWindow(window, SW_SHOWNA), true);
}

}  // namespace WM::Vmm
