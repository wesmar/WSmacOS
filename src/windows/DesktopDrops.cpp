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
    for (const UINT message : {static_cast<UINT>(WM_DROPFILES), static_cast<UINT>(WM_COPYDATA), 0x0049u /* WM_COPYGLOBALDATA */}) ChangeWindowMessageFilterEx(window, message, MSGFLT_ALLOW, nullptr);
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

void DesktopDrops::Tell(DroppedFn dropped) {
    const std::scoped_lock guard(m_telling);
    m_dropped = std::move(dropped);
}

LRESULT CALLBACK DesktopDrops::Proc(HWND window, UINT message, WPARAM first, LPARAM second) {
    DesktopDrops* const drops = g_drops;
    if (message == g_begin) {
        RevokeDragDrop(window);  // SDL takes files through OLE, which lets none through from a program with fewer rights
        return AcceptFiles(window), 0;
    }
    if (message == WM_DROPFILES && drops) return drops->Take(window, reinterpret_cast<HDROP>(first)), 0;
    return CallWindowProcW(g_before, window, message, first, second);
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
