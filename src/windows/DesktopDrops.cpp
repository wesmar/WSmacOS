// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "windows/DesktopDrops.h"
#include "support/Handle.h"
#include <ole2.h>
#include <atomic>
#include <chrono>

#pragma comment(lib, "ole32.lib")

namespace WM::Windows {
namespace {

constexpr std::chrono::milliseconds kPatience(100);  // for the library; without a word from it the mouse was there before

constexpr UINT_PTR kGiveUp = 0x57534D;  // the timer until the button comes up in macOS, see DragOut::Go

std::atomic<DesktopDrops*> g_drops = nullptr;  // one window of the library in a process
std::atomic<WNDPROC> g_before = nullptr;
const UINT g_begin = RegisterWindowMessageW(L"WSmacOS.DesktopDrops");

}  // namespace

std::vector<std::wstring> TakeFiles(HDROP drop) {
    const Unique<traits::NullIsInvalid<HDROP, [](HDROP taken) { DragFinish(taken); }>> taken(drop);
    std::vector<std::wstring> files;
    for (UINT i = 0, count = DragQueryFileW(drop, 0xFFFF'FFFF, nullptr, 0); i < count; ++i) {
        std::wstring file(DragQueryFileW(drop, i, nullptr, 0), L'\0');
        if (DragQueryFileW(drop, i, file.data(), static_cast<UINT>(file.size() + 1))) files.push_back(std::move(file));
    }
    return files;
}

void AcceptFiles(HWND window) {
    DragAcceptFiles(window, TRUE);
    for (const UINT message : {static_cast<UINT>(WM_DROPFILES), static_cast<UINT>(WM_COPYDATA), 0x0049u /* WM_COPYGLOBALDATA */})
        ChangeWindowMessageFilterEx(window, message, MSGFLT_ALLOW, nullptr);
}

DesktopDrops::~DesktopDrops() { g_drops = nullptr; }  // the window keeps our procedure, which does nothing then

void DesktopDrops::Watch(HWND picture) {
    const auto before = reinterpret_cast<WNDPROC>(GetWindowLongPtrW(picture, GWLP_WNDPROC));
    if (!before || before == Proc) return;
    g_before = before;
    g_drops = this;
    SetWindowLongPtrW(picture, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(Proc));
    PostMessageW(picture, g_begin, 0, 0);
}

void DesktopDrops::Tell(DroppedFn dropped, std::function<void()> pressed) {
    const std::scoped_lock guard(m_telling);
    m_dropped = std::move(dropped);
    m_pressed = std::move(pressed);
}

void DesktopDrops::Lead(std::shared_ptr<DragOut> out) { m_out = std::move(out); }

LRESULT CALLBACK DesktopDrops::Proc(HWND window, UINT message, WPARAM first, LPARAM second) {
    DesktopDrops* const drops = g_drops;
    if (message == g_begin) {
        RevokeDragDrop(window);  // SDL takes files through OLE, which lets none through from a program with fewer rights
        AcceptFiles(window);
        return 0;
    }
    if (message == WM_DROPFILES && drops) {
        drops->Take(window, reinterpret_cast<HDROP>(first));
        return 0;
    }
    if (drops && drops->m_out) return drops->Press(window, message, first, second);
    return CallWindowProcW(g_before, window, message, first, second);
}

LRESULT DesktopDrops::Press(HWND window, UINT message, WPARAM first, LPARAM second) {
    const auto usual = [&] { return CallWindowProcW(g_before, window, message, first, second); };
    switch (message) {
    case WM_LBUTTONDOWN: {
        m_out->Nothing();
        const std::scoped_lock guard(m_telling);
        if (m_pressed) m_pressed();
        break;
    }
    case WM_LBUTTONUP: m_out->Nothing(); break;
    case WM_MOUSEMOVE:
        if (m_leaving || (first & MK_LBUTTON && m_out->Carrying() && Leave(window))) return 0;
        break;
    case WM_CAPTURECHANGED:
        if (m_leaving) return 0;  // Windows has the mouse, and macOS holds the files
        break;
    case WM_TIMER:
        if (first != kGiveUp) break;
        KillTimer(window, kGiveUp);
        return CallWindowProcW(g_before, window, WM_LBUTTONUP, 0, m_left);
    default: break;
    }
    return usual();
}

bool DesktopDrops::Leave(HWND window) {
    const auto home = [window](HWND under) { return under == window; };
    POINT at;
    if (!GetCursorPos(&at) || home(WindowFromPoint(at))) return false;
    m_leaving = true;
    const DragOut::End end = m_out->Go(home);
    m_leaving = false;
    GetCursorPos(&at);
    ScreenToClient(window, &at);
    m_left = MAKELPARAM(at.x, at.y);
    if (end == DragOut::End::Over) {
        SetTimer(window, kGiveUp, DragOut::kGiveUpMs, nullptr);
        return true;
    }
    CallWindowProcW(g_before, window, WM_MOUSEMOVE, MK_LBUTTON, m_left);  // macOS goes on here
    if (end == DragOut::End::Back) SetCapture(window);
    else CallWindowProcW(g_before, window, WM_LBUTTONUP, 0, m_left);
    return true;
}

void DesktopDrops::Take(HWND window, HDROP drop) {
    POINT at{};
    DragQueryPoint(drop, &at);
    std::vector<std::wstring> files = TakeFiles(drop);
    {
        const std::scoped_lock guard(m_lock);
        m_place = m_mouse;
        m_awaited = true;
    }
    CallWindowProcW(g_before, window, WM_MOUSEMOVE, 0, MAKELPARAM(at.x, at.y));
    const std::scoped_lock guard(m_telling);
    if (m_dropped) m_dropped(std::move(files));
}

bool DesktopDrops::Moved(const Place& mouse) {
    const std::scoped_lock guard(m_lock);
    m_mouse = mouse;
    if (std::exchange(m_awaited, false)) {
        m_place = mouse;
        m_moved.notify_all();
    }
    return !m_held;
}

void DesktopDrops::Hold(bool held) {
    const std::scoped_lock guard(m_lock);
    m_held = held;
}

DesktopDrops::Place DesktopDrops::Dropped() {
    std::unique_lock guard(m_lock);
    m_moved.wait_for(guard, kPatience, [this] { return !m_awaited; });
    m_awaited = false;
    return m_place;
}

}  // namespace WM::Windows
