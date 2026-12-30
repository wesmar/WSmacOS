// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "vmm/Picture.h"
#include "support/Handle.h"
#include <dwmapi.h>
#include <algorithm>
#include <cstdint>
#include <string_view>
#include <vector>

#pragma comment(lib, "dwmapi.lib")

namespace WM::Vmm {
namespace {

// Without the shadow, which belongs to the window but shows what is behind it.
RECT PlaceOf(HWND window) {
    RECT place{};
    if (FAILED(DwmGetWindowAttribute(window, DWMWA_EXTENDED_FRAME_BOUNDS, &place, sizeof place))) GetWindowRect(window, &place);
    return place;
}

// Visible for Windows, and not on another desktop or hidden by the system.
bool OnScreen(HWND window) {
    DWORD cloaked = 0;
    return IsWindowVisible(window) && !IsIconic(window) && !(SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof cloaked)) && cloaked);
}

std::int64_t AreaOf(const RECT& r) { return static_cast<std::int64_t>(std::max(r.right - r.left, 0l)) * std::max(r.bottom - r.top, 0l); }

std::int64_t AreaOf(HRGN region) {
    std::vector<std::uint64_t> bytes(GetRegionData(region, 0, nullptr) / sizeof(std::uint64_t) + 1);
    auto* data = reinterpret_cast<RGNDATA*>(bytes.data());
    if (!GetRegionData(region, static_cast<DWORD>(bytes.size() * sizeof(std::uint64_t)), data)) return 0;
    std::int64_t area = 0;
    for (DWORD i = 0; i < data->rdh.nCount; ++i) area += AreaOf(reinterpret_cast<const RECT*>(data->Buffer)[i]);
    return area;
}

}  // namespace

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

bool PictureSeen(DWORD process) {
    const HWND window = FindPicture(process);
    if (!window || !OnScreen(window)) return false;
    const RECT whole = PlaceOf(window);
    struct Search {
        HWND window;
        DWORD process;
        Gdi<HRGN> left;
    } search{window, process, Gdi<HRGN>(CreateRectRgnIndirect(&whole))};
    if (!search.left) return true;
    // From the front to the back, as far as the window itself.
    EnumWindows([](HWND above, LPARAM context) -> BOOL {
        const Search& search = *reinterpret_cast<const Search*>(context);
        if (above == search.window) return FALSE;
        DWORD owner = 0;
        GetWindowThreadProcessId(above, &owner);
        if (owner == search.process || owner == GetCurrentProcessId() || !OnScreen(above)) return TRUE;
        if (GetWindowLongPtrW(above, GWL_EXSTYLE) & WS_EX_TRANSPARENT) return TRUE;  // the overlays of graphics drivers and the like
        const RECT place = PlaceOf(above);
        const Gdi<HRGN> taken(CreateRectRgnIndirect(&place));
        if (taken) CombineRgn(search.left.get(), search.left.get(), taken.get(), RGN_DIFF);
        return TRUE;
    }, reinterpret_cast<LPARAM>(&search));
    return 2 * AreaOf(search.left.get()) >= AreaOf(whole);
}

bool ShowPicture(DWORD process) {
    const HWND window = FindPicture(process);
    if (!window) return false;
    ShowWindow(window, IsIconic(window) ? SW_RESTORE : SW_SHOW);
    SetForegroundWindow(window);
    return true;
}

bool HidePicture(DWORD process) {
    const HWND window = FindPicture(process);
    return window && (ShowWindow(window, SW_HIDE), true);
}

bool FillScreen(DWORD process) {
    static const UINT ask = RegisterWindowMessageW(L"reims-vgpu.FullScreen");  // the library has the window, and does it
    return ShowPicture(process) && PostMessageW(FindPicture(process), ask, 0, 0);
}

bool FillsScreen(DWORD process) {
    const HWND window = FindPicture(process);
    MONITORINFO monitor{.cbSize = sizeof monitor};
    RECT at;
    return window && !(GetWindowLongPtrW(window, GWL_STYLE) & WS_CAPTION) && GetWindowRect(window, &at) &&
           GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor) && EqualRect(&at, &monitor.rcMonitor);
}

bool ReturnPicture(DWORD process) {
    const HWND window = FindPicture(process);
    return window && (ShowWindow(window, SW_SHOWNA), true);
}

}  // namespace WM::Vmm
