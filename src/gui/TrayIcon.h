// WSmacOS © 2026 Marek Wesołowski - wesmar
// The icon in the notification area. It belongs to the main window, which stays behind it, hidden, for as long
// as macOS runs: the menu of the icon is made of the window's own commands.
#pragma once
#include "support/Handle.h"
#include <Windows.h>
#include <shellapi.h>
#include <string>

namespace WM::Ui {

class TrayIcon {
public:
    static constexpr UINT kMessage = WM_APP + 60;  // from Explorer to the window

    TrayIcon() = default;
    ~TrayIcon() { Show(false); }
    TrayIcon(const TrayIcon&) = delete;
    TrayIcon& operator=(const TrayIcon&) = delete;

    void Attach(HWND window);
    void Show(bool shown);
    [[nodiscard]] bool shown() const noexcept { return m_shown; }
    void SetDot(bool dot);  // something waits for the person: a new version
    void SetTip(const std::wstring& tip);  // some lines, 127 characters in all
    void Notify(const std::wstring& title, const std::wstring& text) const;

    enum class Event { None, Open, Menu };
    // What a message to the window means; `at`: where on the screen the menu belongs.
    Event Read(UINT message, WPARAM wParam, LPARAM lParam, POINT& at);

private:
    void Add();
    [[nodiscard]] IconHandle Icon() const;
    [[nodiscard]] NOTIFYICONDATAW Data(UINT flags) const;

    HWND m_window = nullptr;
    UINT m_taskbarCreated = 0;
    bool m_shown = false, m_dot = false;
    std::wstring m_tip;
};

}  // namespace WM::Ui
