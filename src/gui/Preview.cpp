// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "gui/Preview.h"
#include "vmm/Picture.h"
#include <algorithm>
#include <utility>

#pragma comment(lib, "dwmapi.lib")

namespace WM::Ui {
namespace {

Preview* g_preview = nullptr;  // Windows gives its events no context; there is one main window

}  // namespace

void Preview::Attach(HWND owner, UINT changed) {
    m_owner = owner;
    m_changed = changed;
    g_preview = this;
}

void Preview::Follow(DWORD process) {
    if (std::exchange(m_process, process) == process) return;
    Let();
    m_shows.reset();
    m_sizes.reset();
    if (!process) return;
    m_shows.reset(SetWinEventHook(EVENT_OBJECT_DESTROY, EVENT_OBJECT_HIDE, nullptr, OnEvent, process, 0, WINEVENT_OUTOFCONTEXT));
    m_sizes.reset(SetWinEventHook(EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND, nullptr, OnEvent, process, 0, WINEVENT_OUTOFCONTEXT));
    Refresh();
}

void Preview::Let() {
    if (m_thumbnail) DwmUnregisterThumbnail(std::exchange(m_thumbnail, nullptr));
    m_source = nullptr;
}

// Windows has no picture of a window that is hidden or minimised.
bool Preview::Refresh() {
    HWND source = Vmm::FindPicture(m_process);
    if (source && (!IsWindowVisible(source) || IsIconic(source))) source = nullptr;
    if (source == m_source) return false;
    const bool before = shown();
    Let();
    if (source && SUCCEEDED(DwmRegisterThumbnail(m_owner, source, &m_thumbnail))) m_source = source;
    return shown() || before;
}

RECT Preview::Place(const RECT& area) {
    if (!m_thumbnail) return {};
    SIZE size{};
    RECT inside{};
    if (GetClientRect(m_source, &inside)) size = {inside.right, inside.bottom};  // without its title bar
    if (size.cx <= 0 || size.cy <= 0) size = {16, 9};
    const int width = std::max<int>(area.right - area.left, 0), height = std::max<int>(area.bottom - area.top, 0);
    const int wide = std::min(width, MulDiv(height, size.cx, size.cy)), high = std::min(height, MulDiv(wide, size.cy, size.cx));
    const int left = area.left + (width - wide) / 2, top = area.top;
    const RECT place{left, top, left + wide, top + high};
    DWM_THUMBNAIL_PROPERTIES how{};
    how.dwFlags = DWM_TNP_RECTDESTINATION | DWM_TNP_VISIBLE | DWM_TNP_SOURCECLIENTAREAONLY;
    how.rcDestination = place;
    how.fVisible = wide > 0 && high > 0;
    how.fSourceClientAreaOnly = TRUE;
    DwmUpdateThumbnailProperties(m_thumbnail, &how);
    return place;
}

void CALLBACK Preview::OnEvent(HWINEVENTHOOK, DWORD, HWND window, LONG object, LONG child, DWORD, DWORD) {
    if (!window || object != OBJID_WINDOW || child != CHILDID_SELF || !g_preview || GetAncestor(window, GA_ROOT) != window) return;
    PostMessageW(g_preview->m_owner, g_preview->m_changed, 0, 0);
}

}  // namespace WM::Ui
