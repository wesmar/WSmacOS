// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "vmm/Curtain.h"
#include "vmm/Picture.h"
#include <algorithm>
#include <cstdint>
#include <initializer_list>
#include <span>
#include <utility>

namespace WM::Vmm {
namespace {

constexpr wchar_t kClass[] = L"WSmacOS.Curtain";
constexpr int kWidth = 720, kTitle = 26, kDetail = 15, kGap = 12;  // in units of 1/96 inch
constexpr COLORREF kWhite = RGB(255, 255, 255), kGrey = RGB(150, 150, 150);

thread_local Curtain* t_curtain = nullptr;

struct Line {
    const std::wstring& text;
    int height;
    int weight;
    COLORREF colour;
};

// The words as light on nothing: each pixel is as solid as it is bright.
bool Paint(HWND window, std::initializer_list<Line> lines, int width, int gap) {
    const Unique<traits::NullIsInvalid<HDC, DeleteDC>> canvas(CreateCompatibleDC(nullptr));
    if (!canvas) return false;
    SetBkMode(canvas.get(), TRANSPARENT);

    // Once to measure, once to draw.
    SIZE size{width, 0};
    const auto each = [&](UINT how) {
        int top = 0;
        for (const Line& line : lines) {
            if (line.text.empty()) continue;
            const Unique<traits::NullIsInvalid<HFONT, traits::DeleteGdi>> font(CreateFontW(
                -line.height, 0, 0, 0, line.weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, 0,
                L"Segoe UI"));
            const HGDIOBJ before = SelectObject(canvas.get(), font.get());
            SetTextColor(canvas.get(), line.colour);
            RECT place{0, top, width, top};
            DrawTextW(canvas.get(), line.text.c_str(), -1, &place, DT_WORDBREAK | DT_NOPREFIX | DT_CENTER | DT_CALCRECT);
            const int height = place.bottom - place.top;
            place = {0, top, width, top + height};
            if (!how) DrawTextW(canvas.get(), line.text.c_str(), -1, &place, DT_WORDBREAK | DT_NOPREFIX | DT_CENTER);
            SelectObject(canvas.get(), before);
            top += height + gap;
        }
        return top - gap;
    };
    size.cy = each(DT_CALCRECT);

    const BITMAPINFO info{.bmiHeader = {.biSize = sizeof(BITMAPINFOHEADER), .biWidth = size.cx, .biHeight = -size.cy, .biPlanes = 1, .biBitCount = 32}};
    void* bits = nullptr;
    const Unique<traits::NullIsInvalid<HBITMAP, traits::DeleteGdi>> picture(CreateDIBSection(canvas.get(), &info, DIB_RGB_COLORS, &bits, nullptr, 0));
    if (!picture) return false;
    const HGDIOBJ before = SelectObject(canvas.get(), picture.get());
    each(0);
    GdiFlush();
    const std::span pixels(static_cast<std::uint32_t*>(bits), static_cast<std::size_t>(size.cx) * static_cast<std::size_t>(size.cy));
    for (std::uint32_t& pixel : pixels) pixel = (pixel & 0xFFFFFF) | (pixel & 0xFF) << 24;

    RECT inside{};
    GetClientRect(GetParent(window), &inside);
    POINT from{}, to{(inside.right - size.cx) / 2, (inside.bottom - size.cy) / 2};
    BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    const bool painted = UpdateLayeredWindow(window, nullptr, &to, &size, canvas.get(), &from, 0, &blend, ULW_ALPHA);
    SelectObject(canvas.get(), before);
    return painted;
}

}  // namespace

Curtain::Curtain(std::wstring title, std::wstring detail, std::wstring hint)
    : m_title(std::move(title)), m_detail(std::move(detail)), m_hint(std::move(hint)), m_thread([this] { Run(); }) {}

Curtain::~Curtain() {
    m_over = true;
    SetEvent(m_change.get());
    m_thread.join();
}

void Curtain::Show(bool shown) {
    if (m_shown.exchange(shown) != shown) SetEvent(m_change.get());
}

// The library's window belongs to a thread of its own, so everything we do with it waits for that thread: ours is
// there for nothing else.
void Curtain::Run() {
    const HINSTANCE program = GetModuleHandleW(nullptr);
    WNDCLASSW type{};
    type.lpfnWndProc = DefWindowProcW;
    type.hInstance = program;
    type.lpszClassName = kClass;
    RegisterClassW(&type);
    t_curtain = this;

    Unique<traits::NullIsInvalid<HWINEVENTHOOK, UnhookWinEvent>> hook;
    const HANDLE change = m_change.get();
    while (!m_over) {
        if (m_shown && !hook) {
            hook.reset(SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_LOCATIONCHANGE, nullptr, Moved, GetCurrentProcessId(), 0, WINEVENT_OUTOFCONTEXT));
            Place();  // it may be there already
        } else if (!m_shown && hook) {
            hook.reset();
            if (m_words) DestroyWindow(std::exchange(m_words, nullptr));
            m_place = {};
        }
        MsgWaitForMultipleObjects(1, &change, FALSE, INFINITE, QS_ALLINPUT);
        for (MSG message; PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE);) DispatchMessageW(&message);
    }
    hook.reset();
    if (m_words) DestroyWindow(m_words);
}

void Curtain::Place() {
    const HWND window = FindPicture(GetCurrentProcessId());
    RECT inside{};
    if (!window || !IsWindowVisible(window) || !GetClientRect(window, &inside) || !inside.right || !inside.bottom) return;
    if (!IsWindow(m_words)) {  // it went with the window it was in
        m_words = CreateWindowExW(
            WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_NOPARENTNOTIFY, kClass, L"", WS_CHILD | WS_DISABLED, 0, 0, 0, 0, window, nullptr,
            GetModuleHandleW(nullptr), nullptr);
        m_place = {};
        if (!m_words) return;
    }
    if (EqualRect(&inside, &m_place)) return;
    m_place = inside;
    const int dpi = static_cast<int>(GetDpiForWindow(window));
    const auto scaled = [&](int size) { return MulDiv(size, dpi, USER_DEFAULT_SCREEN_DPI); };
    if (Paint(
            m_words,
            {{m_title, scaled(kTitle), FW_SEMIBOLD, kWhite}, {m_detail, scaled(kDetail), FW_NORMAL, kGrey}, {m_hint, scaled(kDetail), FW_NORMAL, kGrey}},
            std::min(static_cast<int>(inside.right), scaled(kWidth)), scaled(kGap)))
        ShowWindow(m_words, SW_SHOWNA);
}

void CALLBACK Curtain::Moved(HWINEVENTHOOK, DWORD event, HWND window, LONG object, LONG child, DWORD, DWORD) {
    if (object != OBJID_WINDOW || child != CHILDID_SELF || (event != EVENT_OBJECT_SHOW && event != EVENT_OBJECT_LOCATIONCHANGE)) return;
    if (window && window != t_curtain->m_words && t_curtain->m_shown) t_curtain->Place();
}

}  // namespace WM::Vmm
