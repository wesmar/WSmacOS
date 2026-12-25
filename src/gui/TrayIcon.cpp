// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "gui/TrayIcon.h"
#include "resources/resource.h"
#include <CommCtrl.h>
#include <windowsx.h>
#include <utility>

namespace WM::Ui {
namespace {

constexpr UINT kIcon = 1;

template <std::size_t N>
void Copy(wchar_t (&field)[N], const std::wstring& text) {
    wcsncpy_s(field, text.c_str(), _TRUNCATE);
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
    IconHandle icon;
    LoadIconMetric(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_APP), LIM_SMALL, icon.put());
    data.hIcon = icon.get();
    Copy(data.szTip, m_tip);
    Shell_NotifyIconW(NIM_ADD, &data);
    data.uVersion = NOTIFYICON_VERSION_4;
    Shell_NotifyIconW(NIM_SETVERSION, &data);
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
