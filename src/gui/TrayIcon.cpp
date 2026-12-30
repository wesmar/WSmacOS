// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "gui/TrayIcon.h"
#include "resources/resource.h"
#include <CommCtrl.h>
#include <windowsx.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>

namespace WM::Ui {
namespace {

constexpr UINT kIcon = 1;

template <std::size_t N>
void Copy(wchar_t (&field)[N], const std::wstring& text) {
    wcsncpy_s(field, text.c_str(), _TRUNCATE);
}

// The icon with an orange dot in its corner, cut out of the picture so that it is seen on every taskbar. As in WSA-Next.
IconHandle WithDot(HICON base) {
    ICONINFO info{};
    if (!GetIconInfo(base, &info)) return {};
    const Gdi<HBITMAP> color(info.hbmColor), mask(info.hbmMask);
    BITMAP picture{};
    if (!color || !GetObjectW(color.get(), sizeof picture, &picture) || picture.bmBitsPixel != 32) return {};
    const int w = picture.bmWidth, h = picture.bmHeight;
    std::vector<std::uint32_t> pixels(static_cast<std::size_t>(w) * static_cast<std::size_t>(h));
    BITMAPINFO format{};
    format.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB};
    const HDC screen = GetDC(nullptr);
    const bool read = GetDIBits(screen, color.get(), 0, static_cast<UINT>(h), pixels.data(), &format, DIB_RGB_COLORS) == h;
    ReleaseDC(nullptr, screen);
    if (!read) return {};
    const float radius = static_cast<float>(w) * 0.21f, ring = radius + std::max(1.0f, static_cast<float>(w) * 0.07f);
    const float left = static_cast<float>(w) - radius - 0.5f, top = static_cast<float>(h) - radius - 0.5f;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const float away = std::hypot(static_cast<float>(x) + 0.5f - left, static_cast<float>(y) + 0.5f - top);
            if (away >= ring + 0.5f) continue;
            std::uint32_t& pixel = pixels[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)];
            const float dot = std::clamp(radius + 0.5f - away, 0.0f, 1.0f);
            const float under = static_cast<float>(pixel >> 24) / 255.0f * (1.0f - std::clamp(ring + 0.5f - away, 0.0f, 1.0f)) * (1.0f - dot),
                        all = dot + under;
            const auto mixed = [&](float orange, int shift) {
                return all > 0 ? static_cast<std::uint32_t>(std::lround((orange * dot + static_cast<float>(pixel >> shift & 0xFF) * under) / all)) << shift
                               : 0u;
            };
            pixel = static_cast<std::uint32_t>(std::lround(all * 255.0f)) << 24 | mixed(0xF7, 16) | mixed(0x63, 8) | mixed(0x0C, 0);
        }
    const Gdi<HBITMAP> dotted(CreateBitmap(w, h, 1, 32, pixels.data()));
    ICONINFO made{TRUE, 0, 0, mask.get(), dotted.get()};
    return dotted ? IconHandle(CreateIconIndirect(&made)) : IconHandle();
}

}  // namespace

NOTIFYICONDATAW TrayIcon::Data(UINT flags) const {
    NOTIFYICONDATAW data{sizeof data};
    data.hWnd = m_window;
    data.uID = kIcon;
    data.uFlags = flags;
    return data;
}

void TrayIcon::Attach(HWND window) {
    m_window = window;
    m_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    // The window is elevated and Explorer is not.
    for (const UINT message : {kMessage, m_taskbarCreated}) ChangeWindowMessageFilterEx(window, message, MSGFLT_ALLOW, nullptr);
}

void TrayIcon::Show(bool shown) {
    if (!m_window || std::exchange(m_shown, shown) == shown) return;
    if (shown) return Add();
    auto data = Data(0);
    Shell_NotifyIconW(NIM_DELETE, &data);
}

void TrayIcon::Add() {
    auto data = Data(NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP);
    data.uCallbackMessage = kMessage;
    const IconHandle icon = Icon();
    data.hIcon = icon.get();
    Copy(data.szTip, m_tip);
    Shell_NotifyIconW(NIM_ADD, &data);
    data.uVersion = NOTIFYICON_VERSION_4;
    Shell_NotifyIconW(NIM_SETVERSION, &data);
}

IconHandle TrayIcon::Icon() const {
    IconHandle icon;
    LoadIconMetric(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_APP), LIM_SMALL, icon.put());
    if (IconHandle dotted = m_dot && icon ? WithDot(icon.get()) : IconHandle()) return dotted;
    return icon;
}

void TrayIcon::SetDot(bool dot) {
    if (std::exchange(m_dot, dot) == dot || !m_shown) return;
    auto data = Data(NIF_ICON);
    const IconHandle icon = Icon();
    data.hIcon = icon.get();
    Shell_NotifyIconW(NIM_MODIFY, &data);
}

void TrayIcon::SetTip(const std::wstring& tip) {
    if (std::exchange(m_tip, tip) == tip || !m_shown) return;
    auto data = Data(NIF_TIP | NIF_SHOWTIP);
    Copy(data.szTip, tip);
    Shell_NotifyIconW(NIM_MODIFY, &data);
}

void TrayIcon::Notify(const std::wstring& title, const std::wstring& text) const {
    if (!m_shown) return;
    auto data = Data(NIF_INFO);
    data.dwInfoFlags = NIIF_INFO | NIIF_RESPECT_QUIET_TIME;
    Copy(data.szInfoTitle, title);
    Copy(data.szInfo, text);
    Shell_NotifyIconW(NIM_MODIFY, &data);
}

TrayIcon::Event TrayIcon::Read(UINT message, WPARAM wParam, LPARAM lParam, POINT& at) {
    if (message == m_taskbarCreated && m_taskbarCreated && m_shown) Add();  // Explorer started again without it
    if (message != kMessage) return Event::None;
    at = {GET_X_LPARAM(wParam), GET_Y_LPARAM(wParam)};
    switch (LOWORD(lParam)) {
    case NIN_SELECT:
    case NIN_KEYSELECT:
    case NIN_BALLOONUSERCLICK: return Event::Open;
    case WM_CONTEXTMENU: return Event::Menu;
    default: return Event::None;
    }
}

}  // namespace WM::Ui
