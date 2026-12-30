// WSmacOS © 2026 Marek Wesołowski - wesmar
// Files of Windows that the person lets go over the window with the whole desktop of macOS. That window is the library's, and
// only the library knows which point of macOS lies under the mouse. So the mouse is moved to where the files were let go, and
// what the library says next is the place. The other way, too: files of macOS that leave this window, see DragOut.h.
#pragma once
#include "windows/DragOut.h"
#include <Windows.h>
#include <shellapi.h>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace WM::Windows {

// The files, and that they have been taken.
std::vector<std::wstring> TakeFiles(HDROP drop);
// A window that Explorer, which has fewer rights than we have, may give files to: they come with WM_DROPFILES.
void AcceptFiles(HWND window);

class DesktopDrops {
public:
    struct Place {
        std::uint32_t x = 0, y = 0, width = 0, height = 0;  // on the display of macOS, and its size
    };
    using DroppedFn = std::function<void(std::vector<std::wstring> files)>;

    DesktopDrops() = default;
    ~DesktopDrops();
    DesktopDrops(const DesktopDrops&) = delete;
    DesktopDrops& operator=(const DesktopDrops&) = delete;

    void Watch(HWND picture);        // again for the same window: nothing
    void Tell(DroppedFn dropped, std::function<void()> pressed = {});  // from the thread of that window; nullptr: nobody, and none is under way any more
    void Lead(std::shared_ptr<DragOut> out);  // before the first Watch
    bool Moved(const Place& mouse);  // the library says where it is; false: it has files, and is not the person's
    void Hold(bool held);
    Place Dropped();                 // where the last files were let go

private:
    static LRESULT CALLBACK Proc(HWND window, UINT message, WPARAM first, LPARAM second);
    void Take(HWND window, HDROP drop);
    bool Leave(HWND window);  // files of macOS have left the window, and Windows has dragged them
    LRESULT Press(HWND window, UINT message, WPARAM first, LPARAM second);

    // Of the thread of the window, but for the first:
    std::shared_ptr<DragOut> m_out;
    bool m_leaving = false;
    LPARAM m_left = 0;  // where the mouse was then

    std::mutex m_telling;  // held while somebody is told
    DroppedFn m_dropped;
    std::function<void()> m_pressed;  // the button has gone down in macOS
    std::mutex m_lock;     // of the rest
    std::condition_variable m_moved;
    Place m_mouse, m_place;
    bool m_awaited = false, m_held = false;
};

}  // namespace WM::Windows
