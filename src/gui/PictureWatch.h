// WSmacOS © 2026 Marek Wesołowski - wesmar
// Tells the main window that the window of macOS may be seen now, or may not be any more: it came, went, was minimised,
// or another window moved in front of it. Windows tells it, nothing is asked in between.
#pragma once
#include "support/Handle.h"
#include <Windows.h>

namespace WM::Ui {

class PictureWatch {
public:
    PictureWatch() = default;
    ~PictureWatch() { Follow(0); }
    PictureWatch(const PictureWatch&) = delete;
    PictureWatch& operator=(const PictureWatch&) = delete;

    // `owner` gets the message `changed`, sometimes for nothing.
    void Attach(HWND owner, UINT changed);
    // The machine of this process from now on; 0: of none.
    void Follow(DWORD process);

private:
    using Hook = Unique<traits::NullIsInvalid<HWINEVENTHOOK, UnhookWinEvent>>;
    static void CALLBACK OnEvent(HWINEVENTHOOK, DWORD event, HWND window, LONG object, LONG child, DWORD, DWORD);

    HWND m_owner = nullptr;
    UINT m_changed = 0;
    DWORD m_process = 0;
    Hook m_shows, m_order;
};

}  // namespace WM::Ui
