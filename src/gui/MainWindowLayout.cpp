// WSmacOS © 2026 Marek Wesołowski - wesmar
// Main window: layout, window placement and painting.
#include "gui/MainWindow.h"
#include "gui/MainWindowDetail.h"
#include "support/Settings.h"
#include <algorithm>
#include <cmath>
#include <format>

namespace WM::Ui {
using namespace MainWindowDetail;
namespace {

constexpr float kMachineH = kPad + kTitleH + kMetaH + 12 + 3 * kRowH + 2 * 6 + 12 + 4 + 12 + kButtonH + kPad;
constexpr float kLowerH = kPad + kHeaderH + 8 + 6 * kSystemRowH + kPad - 6;

D2D1_COLOR_F LevelColor(Level level) {
    return level == Level::Error     ? Color::Critical
           : level == Level::Warning ? Color::Caution
           : level == Level::Success ? Color::Success
                                     : Color::Text2;
}

}  // namespace

float MainWindow::ContentHeight(bool withLog) const {
    return 4 + kBarH + 6 + kMachineH + 10 + kLowerH + 6 + 28 + kMargin + (withLog ? kLogH : 0);
}

float MainWindow::ButtonWidth() const {
    float widest = m_fonts.F(kButtonW);
    for (const UINT id :
         {CmdStop, CmdStart, CmdInstall, CmdShowPicture, CmdChangeFolder, CmdUpdate, CmdApps, CmdSupport}) {  // one width for the right-hand column
        wchar_t text[128]{};
        GetWindowTextW(GetDlgItem(m_hwnd, static_cast<int>(id)), text, static_cast<int>(std::size(text)));
        widest = std::max(widest, TextWidth(m_fonts, Font::Body, text) + m_fonts.F(22 + 30));
    }
    for (const UINT text : {IDS_MI_SHOW_MACOS, IDS_MI_HIDE_MACOS})  // one button, and nothing moves when it changes
        widest = std::max(widest, TextWidth(m_fonts, Font::Body, Text::Get(text)) + m_fonts.F(22 + 30));
    return std::ceil(widest);
}

void MainWindow::Layout() {
    if (!m_log.hwnd()) return;
    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    const auto& f = m_fonts;
    // The apps panel, while open, stands beside everything else at the right; W is the width left of it.
    m_appsWidth = m_apps.IsOpen() ? static_cast<int>(std::lround(AppsWidth(static_cast<float>(rc.right)))) : 0;
    const float W = static_cast<float>(rc.right - m_appsWidth), H = static_cast<float>(rc.bottom);
    const float m = f.F(kMargin), p = f.F(kPad), bw = ButtonWidth(), bh = f.F(kButtonH), gap = f.F(kGap), row = f.F(kRowH);
    const auto place = [&](UINT id, D2D1_RECT_F r) {
        SetWindowPos(GetDlgItem(m_hwnd, static_cast<int>(id)), nullptr, static_cast<int>(std::lround(r.left)), static_cast<int>(std::lround(r.top)),
                     static_cast<int>(std::lround(r.right - r.left)), static_cast<int>(std::lround(r.bottom - r.top)), SWP_NOZORDER | SWP_NOACTIVATE);
    };
    m_menu.Layout(f.F(6), f.F(4), f.F(kBarH));
    const float left = m + p, right = W - m - p;
    // On the menu bar's line, centred on its text: from the left of the card's right-hand column to the edge of the card.
    const float middle = f.F(4 + kBarH / 2), half = f.F(13);
    place(CmdSupport, {right - bw, middle - half, W - m, middle + half});
    place(CmdApps, {right - 2 * bw - gap, middle - half, right - bw - gap, middle + half});
    place(CmdUpdate, {right - 3 * bw - 2 * gap, middle - half, right - 2 * (bw + gap), middle + half});
    ShowWindow(GetDlgItem(m_hwnd, CmdUpdate), m_newer.empty() ? SW_HIDE : SW_SHOWNA);
    // A card like the others: their margin at the right and the foot, its top on the line of these buttons.
    m_apps.Place({rc.right - m_appsWidth, std::lround(middle - half), rc.right - std::lround(m), rc.bottom - std::lround(m)});
    float y = f.F(4 + kBarH + 6);

    // The macOS card
    m_machineCard = {m, y, W - m, y + f.F(kMachineH)};
    float cy = y + p;
    m_titleRect = {left, cy, right, cy + f.F(kTitleH)};
    cy += f.F(kTitleH);
    m_metaRect = {left, cy, right, cy + f.F(kMetaH)};
    cy += f.F(kMetaH + 12);
    m_labelWidth = f.F(80);
    for (const UINT id : {IDS_LABEL_SIZE, IDS_LABEL_FOLDER, IDS_LABEL_DISK})
        m_labelWidth = std::max(m_labelWidth, std::ceil(TextWidth(f, Font::Label, Text::Get(id)) + f.F(16)));
    m_rowSize = {left, cy, right, cy + row};
    place(CmdSizeMenu, {left + m_labelWidth, cy, right, cy + row});
    cy += row + f.F(6);
    m_rowFolder = {left, cy, right - bw - gap, cy + row};
    place(CmdChangeFolder, {right - bw, cy, right, cy + row});
    cy += row + f.F(6);
    m_rowDisk = {left, cy, right, cy + row};
    cy += row + f.F(12);
    m_progressRect = {left, cy, right, cy + f.F(4)};
    cy += f.F(4 + 12);
    for (const UINT id : kNext) place(id, {right - bw, cy, right, cy + bh});
    place(CmdStop, {right - 2 * bw - gap, cy, right - bw - gap, cy + bh});
    m_statusRect = {left, cy, right - 2 * bw - gap - f.F(12), cy + bh};

    // Log expander and log at the bottom. The cards above keep the height their rows need; the log
    // takes what is left, up to its own height (the smallest window leaves it kLogMinH).
    const float spare = H - f.F(ContentHeight(false)) - f.F(4);
    const float logH = m_logVisible ? std::max(f.F(60), std::min({f.F(kLogH), H * 0.4f, spare})) : 0;
    const float expanderH = f.F(28);
    const float expanderTop = H - m - logH - expanderH - (m_logVisible ? f.F(4) : 0);
    place(
        CmdExpand, {m - f.F(4), expanderTop, m + std::max(f.F(160), TextWidth(f, Font::Strong, Text::Get(IDS_BTN_LOG)) + f.F(80)),
                    expanderTop + expanderH});  // chevron, text, badge
    if (m_logVisible) {
        m_logCard = {m, expanderTop + expanderH + f.F(4), W - m, H - m};
        place(kIdLog, Inset(m_logCard, f.F(4), f.F(4)));
    }

    // This PC (left) and Components (right) share the space between.
    y = m_machineCard.bottom + f.F(10);
    const float bottom = std::max(y + f.F(80), expanderTop - f.F(6));
    const float split = m + (W - 2 * m - f.F(10)) * 0.5f;
    m_systemCard = {m, y, split, bottom};
    m_componentsCard = {split + f.F(10), y, W - m, bottom};
    if (m_preview.shown()) {
        const D2D1_RECT_F r = PreviewRect();
        const RECT picture = m_preview.Place({std::lround(r.left), std::lround(r.top), std::lround(r.right), std::lround(r.bottom)});
        m_previewBottom = static_cast<float>(picture.bottom);
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void MainWindow::SetLogVisible(bool visible, bool resizeWindow) {
    if (visible == m_logVisible) return;
    m_logVisible = visible;
    Settings::WriteDword(L"LogVisible", visible ? 1 : 0);
    if (visible) m_unread = 0;
    m_looks[CmdExpand].expanded = visible;
    m_looks[CmdExpand].badge.clear();
    ShowWindow(m_log.hwnd(), visible ? SW_SHOW : SW_HIDE);
    if (const Access::Window* access = ButtonAccessibility(GetDlgItem(m_hwnd, CmdExpand))) access->ExpandChanged(0, visible);
    m_access.ChildrenChanged();  // the log came or went
    if (resizeWindow && !IsZoomed(m_hwnd) && !IsIconic(m_hwnd)) {
        // Grow / shrink the window by the log height (like "More details" in the copy dialog).
        RECT wr{};
        GetWindowRect(m_hwnd, &wr);
        const int delta = m_fonts.S(static_cast<int>(kLogH)) * (visible ? 1 : -1);
        MONITORINFO mi{sizeof mi};
        GetMonitorInfoW(MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTONEAREST), &mi);
        int height = wr.bottom - wr.top + delta;
        int top = wr.top;
        if (top + height > mi.rcWork.bottom) top = std::max<int>(mi.rcWork.top, mi.rcWork.bottom - height);
        height = std::min<int>(height, mi.rcWork.bottom - mi.rcWork.top);
        SetWindowPos(m_hwnd, nullptr, wr.left, top, wr.right - wr.left, height, SWP_NOZORDER | SWP_NOACTIVATE);
    }
    Layout();
    InvalidateRect(GetDlgItem(m_hwnd, CmdExpand), nullptr, FALSE);
}

namespace {

// The work area (the screen without the taskbar) of the monitor a rectangle is on, or nearest to.
RECT WorkArea(const RECT& r) {
    MONITORINFO mi{sizeof mi};
    GetMonitorInfoW(MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST), &mi);
    return mi.rcWork;
}

bool Inside(const RECT& r, const RECT& area) {
    return r.left >= area.left && r.top >= area.top && r.right <= area.right && r.bottom <= area.bottom;
}

// `r`, no larger than `area`, centred on it.
RECT CentredIn(const RECT& r, const RECT& area) {
    const LONG w = std::min(r.right - r.left, area.right - area.left), h = std::min(r.bottom - r.top, area.bottom - area.top);
    const LONG x = area.left + (area.right - area.left - w) / 2, y = area.top + (area.bottom - area.top - h) / 2;
    return {x, y, x + w, y + h};
}

}  // namespace

void MainWindow::RestorePlacement(int showCommand) {
    const UINT dpi = GetDpiForWindow(m_hwnd);
    RECT window{0, 0, MulDiv(760, static_cast<int>(dpi), 96), MulDiv(static_cast<int>(ContentHeight(m_logVisible)), static_cast<int>(dpi), 96)};
    AdjustWindowRectExForDpi(&window, WS_OVERLAPPEDWINDOW, FALSE, 0, dpi);
    MONITORINFO mi{sizeof mi};
    GetMonitorInfoW(MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTOPRIMARY), &mi);
    window = CentredIn(window, mi.rcWork);

    // The saved place (screen pixels) and the work area of the screen it was on. The same screen,
    // the window wholly on it: there again. Another screen (one unplugged, another resolution) or
    // partly off it: the saved size, no larger than the screen, centred on the nearest screen.
    int sx = 0, sy = 0, sw = 0, sh = 0;
    RECT was{};
    const std::wstring saved = Settings::Read(L"WindowRect");
    const int read = swscanf_s(saved.c_str(), L"%d %d %d %d %ld %ld %ld %ld", &sx, &sy, &sw, &sh, &was.left, &was.top, &was.right, &was.bottom);
    if (read >= 4 && sw > 200 && sh > 200) {
        const RECT r{sx, sy, sx + sw, sy + sh};
        const RECT work = WorkArea(r);
        const bool sameScreen = read == 8 && EqualRect(&was, &work);
        window = sameScreen && Inside(r, work) ? r : CentredIn(r, work);
    }
    SetWindowPos(m_hwnd, nullptr, window.left, window.top, window.right - window.left, window.bottom - window.top, SWP_NOZORDER | SWP_NOACTIVATE);
    Layout();
    ShowWindow(m_hwnd, showCommand == SW_SHOWMINIMIZED || showCommand == SW_MINIMIZE ? SW_SHOWNORMAL : showCommand);
    UpdateWindow(m_hwnd);
}

// A screen unplugged or plugged in, its resolution or the taskbar changed: a window no longer
// wholly on its screen is centred on it (maximized and minimized ones Windows places itself).
void MainWindow::KeepOnScreen() {
    if (IsZoomed(m_hwnd) || IsIconic(m_hwnd)) return;
    RECT r{};
    GetWindowRect(m_hwnd, &r);
    const RECT work = WorkArea(r);
    if (Inside(r, work)) return;
    const RECT centred = CentredIn(r, work);
    SetWindowPos(m_hwnd, nullptr, centred.left, centred.top, centred.right - centred.left, centred.bottom - centred.top, SWP_NOZORDER | SWP_NOACTIVATE);
}

// A share of the window, within bounds (the window's minimum leaves the cards theirs, WM_GETMINMAXINFO).
float MainWindow::AppsWidth(float client) const {
    return std::clamp(client * kAppsShare, m_fonts.F(kAppsMinW), m_fonts.F(kAppsMaxW));
}

namespace {

// Snapped to a side or a corner of the screen (Windows 10 2004 and later): its size is Windows'.
bool Arranged(HWND hwnd) {
    using Function = BOOL(WINAPI*)(HWND);
    static const auto function = reinterpret_cast<Function>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "IsWindowArranged"));
    return function && function(hwnd);
}

}  // namespace

// The panel stands beside the cards: opening it widens the window by the panel's width (to the left
// as well, where the screen ends), closing it narrows the window back - to exactly where it was if
// nothing moved it meanwhile. A maximized or snapped window keeps its size: the cards make room.
void MainWindow::FitApps(bool open) {
    if (IsIconic(m_hwnd)) return;
    // Maximized, the window changes the place it restores to instead of itself. That place is in
    // work-area coordinates; m_beforeApps and m_withApps are screen ones, as the window's own.
    const bool zoomed = IsZoomed(m_hwnd);
    WINDOWPLACEMENT wp{sizeof wp};
    if (zoomed && !GetWindowPlacement(m_hwnd, &wp)) {
        Layout();
        return;
    }
    MONITORINFO mi{sizeof mi};
    GetMonitorInfoW(MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTONEAREST), &mi);
    const LONG dx = mi.rcWork.left - mi.rcMonitor.left, dy = mi.rcWork.top - mi.rcMonitor.top;
    RECT now{}, wr{};
    GetWindowRect(m_hwnd, &now);
    if (zoomed) {
        wr = wp.rcNormalPosition;
        OffsetRect(&wr, dx, dy);
    } else {
        wr = now;
    }
    auto apply = [&](const RECT& r) {
        if (zoomed) {
            wp.rcNormalPosition = r;
            OffsetRect(&wp.rcNormalPosition, -dx, -dy);
            SetWindowPlacement(m_hwnd, &wp);
        } else {
            SetWindowPos(m_hwnd, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
        }
    };
    if (open) {
        m_appsGrowth = 0;
        if (zoomed || !Arranged(m_hwnd)) {
            RECT client{};
            GetClientRect(m_hwnd, &client);
            // Grown by g, the client area is client + g wide and the panel takes AppsWidth of that:
            // g = share * (client + g), within the panel's bounds. (The frame is as wide maximized.)
            const float cards = static_cast<float>(wr.right - wr.left - (now.right - now.left - client.right));
            const float grow = std::clamp(cards * kAppsShare / (1.0f - kAppsShare), m_fonts.F(kAppsMinW), m_fonts.F(kAppsMaxW));
            const RECT work = WorkArea(wr);
            const LONG width = std::min<LONG>(wr.right - wr.left + std::lround(grow), work.right - work.left);
            const LONG left = std::max(work.left, std::min(wr.left, work.right - width));
            m_beforeApps = wr;
            m_appsGrowth = width - (wr.right - wr.left);
            m_withApps = {left, wr.top, left + width, wr.bottom};
            apply(m_withApps);
            if (!zoomed) GetWindowRect(m_hwnd, &m_withApps);  // where Windows put it
        }
    } else if (m_appsGrowth > 0) {
        // Untouched since, it goes back exactly; resized, it loses what the panel takes.
        if (EqualRect(&wr, &m_withApps)) apply(m_beforeApps);
        else apply({wr.left, wr.top, wr.right - (zoomed ? m_appsGrowth : m_appsWidth), wr.bottom});
        m_appsGrowth = 0;
    }
    Layout();
}

void MainWindow::SavePlacement() {
    WINDOWPLACEMENT wp{sizeof wp};
    if (!GetWindowPlacement(m_hwnd, &wp)) return;
    // The normal place is in work-area coordinates (they differ while the taskbar is at the top or
    // the left): in screen ones, as RestorePlacement sets it, with the work area of its screen.
    MONITORINFO mi{sizeof mi};
    GetMonitorInfoW(MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTONEAREST), &mi);
    RECT r = wp.rcNormalPosition;
    OffsetRect(&r, mi.rcWork.left - mi.rcMonitor.left, mi.rcWork.top - mi.rcMonitor.top);
    // The next start opens without the apps panel: where the window was before it grew for it, or
    // (resized since) without the width the panel takes.
    if (m_apps.IsOpen() && m_appsGrowth > 0) {
        if (EqualRect(&r, &m_withApps)) r = m_beforeApps;
        else r.right -= IsZoomed(m_hwnd) ? m_appsGrowth : m_appsWidth;
    }
    const RECT work = WorkArea(r);
    Settings::Write(L"WindowRect", std::format(L"{} {} {} {} {} {} {} {}", r.left, r.top, r.right - r.left, r.bottom - r.top, work.left,
                                               work.top, work.right, work.bottom));
}

void MainWindow::Paint() {
    PaintScope ps(m_hwnd);
    RECT client{};
    GetClientRect(m_hwnd, &client);
    // The bar that moves asks for itself only, sixty times a second.
    const bool all = EqualRect(&ps.area(), &client) != FALSE;
    if (all) m_tips.Cut().clear();
    Ui::Paint(ps.dc(), ps.area(), m_fonts, [&](Canvas& c) {
        if (all) c.CollectCut(&m_tips.Cut());
        c.Clear(Graphics::Get().Base());
        m_menu.Paint(c);
        for (const D2D1_RECT_F* card : {&m_machineCard, &m_systemCard, &m_componentsCard, m_logVisible ? &m_logCard : nullptr}) {
            if (!card) continue;
            c.Fill(*card, Color::Card, m_fonts.F(kRadius));
            c.Stroke(*card, Color::CardStroke, m_fonts.F(kRadius));
        }
        PaintMachineCard(c);
        PaintSystemCard(c);
        if (m_preview.shown()) PaintPreviewCard(c);
        else PaintComponentsCard(c);
    });
}

void MainWindow::PaintMachineCard(Canvas& c) {
    const auto& f = m_fonts;
    const bool running = m_machine.running() && !m_errand;
    // Title with a mark that is green while macOS runs, what is installed on the right.
    const float dot = f.F(5);
    c.Circle({m_titleRect.left + dot, (m_titleRect.top + m_titleRect.bottom) / 2}, dot, running ? Color::Success : Color::AccentText);
    const D2D1_RECT_F title{m_titleRect.left + 3 * dot, m_titleRect.top, m_titleRect.right, m_titleRect.bottom};
    c.Text(Text::Get(IDS_CARD_MACHINE), title, Font::Title, Color::Text);
    c.Text(InstalledText(), m_titleRect, Font::Caption, running ? Color::Success : Color::Text3, Align::Right);
    c.Text(MetaText(), {title.left, m_metaRect.top, m_metaRect.right, m_metaRect.bottom}, Font::Caption, Color::Text2);

    const auto row = [&](const D2D1_RECT_F& r, UINT label, const std::wstring& value) {
        c.Text(Text::Get(label), {r.left, r.top, r.left + m_labelWidth, r.bottom}, Font::Label, Color::Text3);
        c.Text(value, {r.left + m_labelWidth, r.top, r.right, r.bottom}, Font::Body, Color::Text);
    };
    row(m_rowSize, IDS_LABEL_SIZE, {});
    row(m_rowFolder, IDS_LABEL_FOLDER, m_store.folder().wstring());
    row(m_rowDisk, IDS_LABEL_DISK, MachineText());

    const D2D1_RECT_F& t = m_progressRect;
    const float radius = (t.bottom - t.top) / 2;
    c.Fill(t, Color::Track, radius);
    if (m_machine.running() && m_percent) {
        c.Fill({t.left, t.top, t.left + (t.right - t.left) * static_cast<float>(*m_percent) / 100, t.bottom}, Color::AccentText, radius);
    } else if (Waiting()) {
        const float width = t.right - t.left, segment = width * 0.28f;
        const float phase = static_cast<float>((GetTickCount64() - m_animStart) % 1600) / 1600.0f;
        const float x = t.left - segment + (width + segment) * phase;
        c.PushClip(t);
        c.Fill({std::max(x, t.left), t.top, std::min(x + segment, t.right), t.bottom}, Color::AccentText, radius);
        c.PopClip();
    } else if (running) {
        c.Fill(t, Color::Success, radius);
    }
    // A status too long for one line takes two, centred on the buttons beside it; a longer one is cut.
    const float room = m_statusRect.right - m_statusRect.left, tall = TextHeight(f, Font::Caption, m_status, room);
    if (room > 0 && c.Width(m_status, Font::Caption) > room && tall <= f.F(38)) {
        const float top = (m_statusRect.top + m_statusRect.bottom - tall) / 2;
        c.Paragraph(m_status, {m_statusRect.left, top, m_statusRect.right, top + tall}, Font::Caption, LevelColor(m_statusLevel));
    } else {
        c.Text(m_status, m_statusRect, Font::Caption, LevelColor(m_statusLevel));
    }
}

void MainWindow::PaintSystemCard(Canvas& c) {
    const auto& f = m_fonts;
    const float left = m_systemCard.left + f.F(kPad), right = m_systemCard.right - f.F(kPad), icon = f.F(22);
    float y = m_systemCard.top + f.F(kPad);
    c.Text(Text::Get(IDS_CARD_SYSTEM), {left, y, right, y + f.F(kHeaderH)}, Font::Strong, Color::Text);
    y += f.F(kHeaderH + 8);
    if (!m_capabilities) {
        c.Text(Text::Get(IDS_STATUS_READING), {left, y, right, y + f.F(18)}, Font::Caption, Color::Text3);
        return;
    }
    for (const Vmm::Capability& item : *m_capabilities) {
        const wchar_t glyph = item.level == Level::Error ? Icon::StatusError : item.level == Level::Warning ? Icon::Info : Icon::StatusOk;
        c.Text(std::wstring(1, glyph), {left, y + f.F(2), left + icon, y + f.F(20)}, Font::IconSmall, LevelColor(item.level));
        c.Text(item.name, {left + icon, y, right, y + f.F(18)}, Font::Label, Color::Text3);
        c.Text(item.detail, {left + icon, y + f.F(18), right, y + f.F(kSystemRowH - 4)}, Font::Body,
               item.level == Level::Error ? Color::Critical : Color::Text);
        y += f.F(kSystemRowH);
    }
}

D2D1_RECT_F MainWindow::PreviewRect() const {
    const auto& f = m_fonts;
    const D2D1_RECT_F& card = m_componentsCard;
    return {card.left + f.F(kPad), card.top + f.F(kPad + kHeaderH + 8), card.right - f.F(kPad), card.bottom - f.F(kPad + (Installing() ? kHintH : 0))};
}

// Windows lays the picture over this card (gui/Preview.h).
void MainWindow::PaintPreviewCard(Canvas& c) {
    const auto& f = m_fonts;
    const float left = m_componentsCard.left + f.F(kPad), right = m_componentsCard.right - f.F(kPad), y = m_componentsCard.top + f.F(kPad);
    c.Text(Text::Get(IDS_CARD_PREVIEW), {left, y, right, y + f.F(kHeaderH)}, Font::Strong, Color::Text);
    // The installer shows questions that WSmacOS answers.
    if (Installing())
        c.Text(Text::Get(IDS_PREVIEW_HINT), {left, m_previewBottom + f.F(kHintH - 18), right, m_previewBottom + f.F(kHintH)}, Font::Caption, Color::Text3);
}

void MainWindow::PaintComponentsCard(Canvas& c) {
    const auto& f = m_fonts;
    const float left = m_componentsCard.left + f.F(kPad), right = m_componentsCard.right - f.F(kPad);
    float y = m_componentsCard.top + f.F(kPad);
    c.Text(Text::Get(IDS_CARD_COMPONENTS), {left, y, right, y + f.F(kHeaderH)}, Font::Strong, Color::Text);
    y += f.F(kHeaderH + 8);
    // The state pills share one width, wide enough for the longest state.
    float badge = f.F(78);
    for (const Vmm::Part& part : m_parts) badge = std::max(badge, c.Width(Text::Get(StateOf(part)), Font::Caption) + f.F(16));
    for (const Vmm::Part& part : m_parts) {
        const UINT state = StateOf(part);
        const D2D1_COLOR_F color = state == IDS_PART_READY ? Color::Success : Color::Text2;
        const float textRight = right - badge - f.F(8), pillH = f.F(18), middle = y + f.F(kComponentRowH - 4) / 2;
        c.Text(Text::Get(PartName(part.id)), {left, y, textRight, y + f.F(18)}, Font::Body, Color::Text);
        c.Text(part.present() ? std::format(L"{}  \x00B7  {}", part.path.filename().wstring(), FormatBytes(part.bytes)) : part.path.filename().wstring(),
               {left, y + f.F(18), textRight, y + f.F(kComponentRowH - 4)}, Font::Caption, Color::Text3);
        const D2D1_RECT_F pill{right - badge, middle - pillH / 2, right, middle + pillH / 2};
        c.Fill(pill, D2D1_COLOR_F{color.r, color.g, color.b, 0.14f}, pillH / 2);
        c.Text(Text::Get(state), pill, Font::Caption, color, Align::Center);
        y += f.F(kComponentRowH);
    }
}

}  // namespace WM::Ui
