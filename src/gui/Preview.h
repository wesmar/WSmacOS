// WSmacOS © 2026 Marek Wesołowski - wesmar
// The picture of macOS, small, inside a window of ours. Windows draws it from the window of macOS, which belongs to
// another process: this one does nothing for it, and nothing at all happens while the preview is off. It is only to
// look at; clicks do not reach macOS.
#pragma once
#include "support/Handle.h"
#include <Windows.h>
#include <dwmapi.h>

namespace WM::Ui {

class Preview {
public:
    Preview() = default;
    ~Preview() { Follow(0); }
    Preview(const Preview&) = delete;
    Preview& operator=(const Preview&) = delete;

    // `owner` gets the message `changed` when the picture came or went: then it calls Refresh.
    void Attach(HWND owner, UINT changed);
    // The machine of this process from now on; 0: of none.
    void Follow(DWORD process);
    // Whether there is a picture has changed.
    bool Refresh();
    [[nodiscard]] bool shown() const noexcept { return m_thumbnail != nullptr; }
    // As large as fits into `area` of the owner's client area, at its top. Returns where that is.
    RECT Place(const RECT& area);

private:
    using Hook = Unique<traits::NullIsInvalid<HWINEVENTHOOK, UnhookWinEvent>>;
    static void CALLBACK OnEvent(HWINEVENTHOOK, DWORD, HWND window, LONG object, LONG child, DWORD, DWORD);
    void Let();

    HWND m_owner = nullptr, m_source = nullptr;
    UINT m_changed = 0;
    DWORD m_process = 0;
    HTHUMBNAIL m_thumbnail = nullptr;
    Hook m_shows, m_sizes;
};

}  // namespace WM::Ui
