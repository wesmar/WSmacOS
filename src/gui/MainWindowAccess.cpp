// WSmacOS © 2026 Marek Wesołowski - wesmar
// Main window: what screen readers find in it (gui/Accessibility.h) and what they are told.
#include "gui/MainWindow.h"
#include "gui/MainWindowDetail.h"
#include "support/Config.h"
#include <cmath>
#include <cwctype>
#include <format>

namespace WM::Ui {
using namespace MainWindowDetail;
namespace {

// Element ids. The window's child windows (the buttons, the log): kChild + control id.
enum : int {
    kMenuBar = 1, kMachine, kTitle, kInstalled, kMeta, kFolder, kDisk, kStatus, kSystem, kSystemHeading, kComponents, kComponentsHeading,
    kMenuFirst = 100, kSystemRowFirst = 200, kComponentFirst = 300, kChild = 10000,
};

RECT Round(const D2D1_RECT_F& r) { return {std::lround(r.left), std::lround(r.top), std::lround(r.right), std::lround(r.bottom)}; }

std::wstring Labeled(UINT label, const std::wstring& value) { return Text::Get(label) + L": " + value; }

}  // namespace

void MainWindow::AccessElements(std::vector<Access::Element>& out) {
    const auto& f = m_fonts;
    const auto add = [&](int id, int parent, Access::Role role, std::wstring name, const D2D1_RECT_F& r) -> Access::Element& {
        Access::Element e;
        e.id = id;
        e.parent = parent;
        e.role = role;
        e.name = std::move(name);
        e.bounds = Round(r);
        out.push_back(std::move(e));
        return out.back();
    };
    // A child window at its place in the reading order, while it is shown.
    const auto child = [&](int parent, int control) {
        const HWND hwnd = control == kIdLog ? m_log.hwnd() : control == kIdApps ? m_apps.hwnd() : GetDlgItem(m_hwnd, control);
        if (!hwnd || !IsWindowVisible(hwnd)) return;
        Access::Element e;
        e.id = kChild + control;
        e.parent = parent;
        e.role = Access::Role::Window;
        e.hwnd = hwnd;
        GetWindowRect(hwnd, &e.bounds);
        MapWindowPoints(nullptr, m_hwnd, reinterpret_cast<POINT*>(&e.bounds), 2);
        out.push_back(std::move(e));
    };

    add(kMenuBar, 0, Access::Role::MenuBar, Config::kAppTitle, m_menu.Bounds());
    for (std::size_t i = 0; i < m_menu.MenuCount(); ++i) {
        auto& item = add(kMenuFirst + static_cast<int>(i), kMenuBar, Access::Role::MenuItem, m_menu.MenuLabel(i), m_menu.MenuRect(i));
        if (const wchar_t key = m_menu.MenuMnemonic(i)) item.accessKey = std::format(L"Alt+{}", static_cast<wchar_t>(std::towupper(key)));
        item.invoke = true;
        item.expanded = m_menu.OpenMenu() == static_cast<int>(i);
    }
    child(0, CmdUpdate);
    child(0, CmdApps);
    child(0, CmdSupport);

    add(kMachine, 0, Access::Role::Group, Text::Get(IDS_CARD_MACHINE), m_machineCard);
    add(kTitle, kMachine, Access::Role::Heading, Text::Get(IDS_CARD_MACHINE), m_titleRect).level = 1;
    add(kInstalled, kMachine, Access::Role::Text, InstalledText(), m_titleRect);
    add(kMeta, kMachine, Access::Role::Text, MetaText(), m_metaRect);
    child(kMachine, CmdSizeMenu);
    add(kFolder, kMachine, Access::Role::Text, Labeled(IDS_LABEL_FOLDER, m_store.folder().wstring()), m_rowFolder);
    child(kMachine, CmdChangeFolder);
    add(kDisk, kMachine, Access::Role::Text, Labeled(IDS_LABEL_DISK, MachineText()), m_rowDisk);
    if (!m_status.empty()) add(kStatus, kMachine, Access::Role::Text, m_status, m_statusRect);
    child(kMachine, CmdStop);
    for (const UINT id : kNext) child(kMachine, id);  // the one that is there

    // This PC and Components: a heading and one element per row.
    const auto rows = [&](int group, int heading, int first, UINT title, const D2D1_RECT_F& card, float height, const std::vector<std::wstring>& texts) {
        const float left = card.left + f.F(kPad), right = card.right - f.F(kPad);
        float y = card.top + f.F(kPad);
        add(group, 0, Access::Role::Group, Text::Get(title), card);
        add(heading, group, Access::Role::Heading, Text::Get(title), {left, y, right, y + f.F(kHeaderH)}).level = 2;
        y += f.F(kHeaderH + 8);
        for (const std::wstring& text : texts) {
            add(first++, group, Access::Role::Text, text, {left, y, right, y + f.F(height)}).offscreen = y + f.F(height) > card.bottom;
            y += f.F(height);
        }
    };
    std::vector<std::wstring> system, parts;
    if (m_capabilities)
        for (const Vmm::Capability& item : *m_capabilities) system.push_back(item.name + L": " + item.detail);
    else system.push_back(Text::Get(IDS_STATUS_READING));
    for (const Vmm::Part& part : m_parts)
        parts.push_back(std::format(L"{}, {}, {}", Text::Get(PartName(part.id)), part.path.filename().wstring(),
                                    Text::Get(StateOf(part))));
    rows(kSystem, kSystemHeading, kSystemRowFirst, IDS_CARD_SYSTEM, m_systemCard, kSystemRowH, system);
    if (m_preview.shown())
        add(kComponents, 0, Access::Role::Group, Text::Get(IDS_CARD_PREVIEW) + (Installing() ? L". " + Text::Get(IDS_PREVIEW_HINT) : L""), m_componentsCard);
    else rows(kComponents, kComponentsHeading, kComponentFirst, IDS_CARD_COMPONENTS, m_componentsCard, kComponentRowH, parts);

    child(0, CmdExpand);
    child(0, kIdLog);
    child(0, kIdApps);
}

void MainWindow::AccessAction(int id, Access::Action action, const std::wstring&) {
    // A menu on the bar opens as with Alt and its letter (with its first item highlighted).
    const int menu = id - kMenuFirst;
    if (menu >= 0 && menu < static_cast<int>(m_menu.MenuCount()) && (action == Access::Action::Invoke || action == Access::Action::Expand))
        m_menu.Open(m_hwnd, menu, true);
}

void MainWindow::DescribeButtons() {
    const auto button = [this](UINT id) { return GetDlgItem(m_hwnd, static_cast<int>(id)); };
    DescribeButton(button(CmdSizeMenu), [](Access::Element& e) {  // a button that opens a menu
        e.name = Labeled(IDS_LABEL_SIZE, e.name);
        e.expanded = false;
    });
    DescribeButton(button(CmdChangeFolder), [this](Access::Element& e) { e.help = Labeled(IDS_LABEL_FOLDER, m_store.folder().wstring()); });
    DescribeButton(button(CmdApps), [this](Access::Element& e) { e.toggled = m_apps.IsOpen(); });
    DescribeButton(button(CmdExpand), [this](Access::Element& e) { e.expanded = m_logVisible; });
}

void MainWindow::Announce(Level level, const std::wstring& text) const {
    m_access.Announce(text, level == Level::Error || level == Level::Warning ? Access::Speech::Important : Access::Speech::Polite);
}

}  // namespace WM::Ui
