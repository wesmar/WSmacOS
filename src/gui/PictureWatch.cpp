// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "gui/PictureWatch.h"
#include <utility>

namespace WM::Ui {
namespace {

PictureWatch* g_watch = nullptr;  // Windows gives its events no context; there is one main window

}  // namespace

void PictureWatch::Attach(HWND owner, UINT changed) {
    m_owner = owner;
    m_changed = changed;
    g_watch = this;
}

void PictureWatch::Follow(DWORD process) {
    if (std::exchange(m_process, process) == process) return;
    m_shows.reset();
    m_order.reset();
    if (!process) return;
    m_shows.reset(SetWinEventHook(EVENT_OBJECT_DESTROY, EVENT_OBJECT_HIDE, nullptr, OnEvent, process, 0, WINEVENT_OUTOFCONTEXT));
    // Of all programs: each of their windows may be in front of it.
    m_order.reset(SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_MINIMIZEEND, nullptr, OnEvent, 0, 0, WINEVENT_OUTOFCONTEXT));
}

void CALLBACK PictureWatch::OnEvent(HWINEVENTHOOK, DWORD event, HWND window, LONG object, LONG child, DWORD, DWORD) {
    if (!g_watch || !window || object != OBJID_WINDOW || child != CHILDID_SELF) return;
    switch (event) {
    case EVENT_SYSTEM_FOREGROUND:
    case EVENT_SYSTEM_MOVESIZEEND:
    case EVENT_SYSTEM_MINIMIZESTART:
    case EVENT_SYSTEM_MINIMIZEEND: break;
    case EVENT_OBJECT_DESTROY:
    case EVENT_OBJECT_SHOW:
    case EVENT_OBJECT_HIDE:
        if (GetAncestor(window, GA_ROOT) != window && event != EVENT_OBJECT_DESTROY) return;
        break;
    default: return;  // menus, scroll bars and what else lies between those numbers
    }
    PostMessageW(g_watch->m_owner, g_watch->m_changed, 0, 0);
}

}  // namespace WM::Ui
