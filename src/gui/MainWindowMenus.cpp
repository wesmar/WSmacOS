// WSmacOS © 2026 Marek Wesołowski - wesmar
// Main window: menu bar, context menus, accelerators and the enabled / checked state of items.
#include "apps/FileTypes.h"
#include "apps/Shortcut.h"
#include "gui/MainWindow.h"
#include "gui/MainWindowDetail.h"
#include "support/Config.h"
#include "vmm/Picture.h"
#include <algorithm>
#include <format>

namespace WM::Ui {
using namespace MainWindowDetail;

void MainWindow::BuildMenus() {
    auto& m = m_menu;
    const auto item = [&m](HMENU menu, UINT id, UINT text, const wchar_t* shortcut = L"", bool radio = false) {
        m.AddItem(menu, id, Text::Get(text), shortcut, radio);
    };
    const auto sizes = [&](HMENU menu) {  // in the Machine menu and in the size combo
        const HMENU memory = m.AddSubmenu(menu, Text::Get(IDS_MI_MEMORY));
        m.AddItem(memory, CmdMemoryAuto, Text::Format(IDS_MI_SIZE_AUTO, Text::Format(IDS_MI_MEMORY_GB, Vmm::DefaultMemoryMb() / 1024)), {}, true);
        m.AddSeparator(memory);
        for (std::size_t i = 0; i < std::size(kMemorySizesGb); ++i)
            m.AddItem(memory, static_cast<UINT>(CmdMemoryFirst + i), Text::Format(IDS_MI_MEMORY_GB, kMemorySizesGb[i]), {}, true);
        const HMENU processors = m.AddSubmenu(menu, Text::Get(IDS_MI_PROCESSORS));
        m.AddItem(processors, CmdProcessorsAuto, Text::Format(IDS_MI_SIZE_AUTO, Vmm::DefaultProcessors()), {}, true);
        m.AddSeparator(processors);
        for (std::size_t i = 0; i < std::size(kProcessorCounts); ++i)
            m.AddItem(processors, static_cast<UINT>(CmdProcessorsFirst + i), std::to_wstring(kProcessorCounts[i]), {}, true);
    };
    // Machine and View, and the icon in the notification area, which has the choices of both.
    const auto machineChoices = [&](HMENU menu) {
        sizes(menu);
        if (m_cards.size() > 1) {
            const HMENU card = m.AddSubmenu(menu, Text::Get(IDS_CHECK_GRAPHICS));
            item(card, CmdCardAuto, IDS_MI_CARD_AUTO, L"", true);
            m.AddSeparator(card);
            for (std::size_t i = 0; i < std::min<std::size_t>(m_cards.size(), CmdCardLast - CmdCardFirst + 1); ++i)
                m.AddItem(card, static_cast<UINT>(CmdCardFirst + i), m_cards[i].name, {}, true);
        }
        m.AddSeparator(menu);
        const HMENU folders = m.AddSubmenu(menu, Text::Get(IDS_MI_FOLDERS));
        const auto& shared = m_store.folders();
        for (std::size_t i = 0; i < std::min(shared.size(), kMostFolders); ++i) {
            const HMENU one = m.AddSubmenu(folders, shared[i].path);
            item(one, static_cast<UINT>(CmdFolderOpen + i), IDS_MI_FOLDER_OPEN);
            item(one, static_cast<UINT>(CmdFolderReadOnly + i), IDS_MI_FOLDER_READ_ONLY);
            m.AddSeparator(one);
            item(one, static_cast<UINT>(CmdFolderRemove + i), IDS_MI_FOLDER_REMOVE);
        }
        if (!shared.empty()) m.AddSeparator(folders);
        item(folders, CmdFolderAdd, IDS_MI_FOLDER_ADD);
        item(menu, CmdClipboard, IDS_MI_CLIPBOARD);
        item(menu, CmdDrive, IDS_MI_DRIVE);
        item(menu, CmdNotices, IDS_MI_NOTICES);
        const HMENU devices = m.AddSubmenu(menu, Text::Get(IDS_MI_DEVICES));
        item(devices, CmdCamera, IDS_MI_CAMERA);
        item(devices, CmdMicrophone, IDS_MI_MICROPHONE);
        item(devices, CmdLocation, IDS_MI_LOCATION);
        item(devices, CmdBluetooth, IDS_MI_BLUETOOTH);
        item(devices, CmdCardReader, IDS_MI_CARD_READER);
        m.AddSeparator(devices);
        if (m_usb.empty()) item(devices, CmdNoUsb, IDS_MI_NO_USB);
        for (std::size_t i = 0; i < std::min<std::size_t>(m_usb.size(), CmdUsbLast - CmdUsbFirst + 1); ++i)
            m.AddItem(devices, static_cast<UINT>(CmdUsbFirst + i), m_usb[i].name);
        m.AddSeparator(menu);
        const HMENU closing = m.AddSubmenu(menu, Text::Get(IDS_MI_CLOSING));
        item(closing, CmdCloseStops, IDS_MI_CLOSE_STOPS, L"", true);
        item(closing, CmdCloseKeeps, IDS_MI_CLOSE_KEEPS, L"", true);
        item(menu, CmdAtLogon, IDS_MI_AT_LOGON);
    };
    m_languages = Text::Available();
    const auto looks = [&](HMENU menu) {
        const HMENU theme = m.AddSubmenu(menu, Text::Get(IDS_MI_THEME));
        item(theme, CmdThemeAuto, IDS_MI_THEME_AUTO, L"", true);
        item(theme, CmdThemeLight, IDS_MI_THEME_LIGHT, L"", true);
        item(theme, CmdThemeDark, IDS_MI_THEME_DARK, L"", true);
        const HMENU language = m.AddSubmenu(menu, Text::Get(IDS_MI_LANGUAGE));
        const auto name = std::ranges::find(m_languages, Text::Detect(), &Text::Language::code);
        m.AddItem(language, CmdLanguageAuto, Text::Format(IDS_LANGUAGE_AUTO, name == m_languages.end() ? Text::Detect() : name->name), {}, true);
        m.AddSeparator(language);
        const std::size_t count = std::min<std::size_t>(m_languages.size(), CmdLanguageLast - CmdLanguageFirst + 1);
        // A long list is shared evenly among columns. Each starts with two rows, the first one with "Windows language"
        // and a line, the others with an empty row and a line, so that the languages stand row by row.
        constexpr std::size_t kRows = 12;
        const std::size_t columns = std::max<std::size_t>(1, (count + kRows - 1) / kRows), rows = std::max<std::size_t>(1, (count + columns - 1) / columns);
        for (std::size_t i = 0; i < count; ++i) {
            if (i && i % rows == 0) {
                m.AddSeparator(language, true, true);
                m.AddSeparator(language);
            }
            const Text::Language& l = m_languages[i];
            m.AddItem(language, static_cast<UINT>(CmdLanguageFirst + i), l.name, l.code == L"en" ? std::wstring() : std::format(L"{}%", l.Coverage()), true);
        }
    };

    const HMENU file = m.AddMenu(Text::Get(IDS_MENU_FILE));
    item(file, CmdInstallApp, IDS_MI_INSTALL_APP, L"Ctrl+O");
    item(file, CmdTakeFiles, IDS_MI_TAKE_FILES);
    item(file, CmdAppsInStart, IDS_MI_APPS_IN_START);
    m.AddSeparator(file);
    item(file, CmdOpenFolder, IDS_MI_OPEN_FOLDER);
    item(file, CmdChangeFolder, IDS_MI_CHANGE_FOLDER);
    m.AddSeparator(file);
    item(file, CmdCheck, IDS_MI_CHECK, L"F5");
    m.AddSeparator(file);
    item(file, CmdExit, IDS_MI_EXIT, L"Ctrl+Q");

    const HMENU machine = m.AddMenu(Text::Get(IDS_MENU_MACHINE));
    item(machine, CmdInstall, IDS_MI_INSTALL);
    item(machine, CmdStart, IDS_MI_START, L"Ctrl+R");
    item(machine, CmdStop, IDS_MI_STOP, L"Ctrl+Shift+R");
    item(machine, CmdRecovery, IDS_MI_RECOVERY);
    const HMENU disk = m.AddSubmenu(machine, Text::Get(IDS_MI_DISK));
    item(disk, CmdMove, IDS_MI_MOVE);
    m.AddSeparator(disk);
    for (std::size_t i = 0; i < std::size(kDiskSizesGb); ++i)
        m.AddItem(disk, static_cast<UINT>(CmdDiskFirst + i), Text::Format(IDS_MI_DISK_MOST, FormatGigabytes(kDiskSizesGb[i])), {}, true);
    item(machine, CmdRemove, IDS_MI_REMOVE);
    m.AddSeparator(machine);
    machineChoices(machine);

    const HMENU view = m.AddMenu(Text::Get(IDS_MENU_VIEW));
    item(view, CmdFullScreen, IDS_MI_FULL_SCREEN, L"Alt+Enter");
    item(view, CmdApps, IDS_MI_APPS, L"Ctrl+P");
    item(view, CmdPreview, IDS_MI_PREVIEW);
    item(view, CmdViewLog, IDS_MI_LOG, L"Ctrl+L");
    item(view, CmdCopyLog, IDS_MI_COPY_LOG);
    item(view, CmdClearLog, IDS_MI_CLEAR_LOG);
    m.AddSeparator(view);
    looks(view);
    m.AddSeparator(view);
    item(view, CmdTray, IDS_MI_TRAY);

    const HMENU help = m.AddMenu(Text::Get(IDS_MENU_HELP));
    item(help, CmdHelpCli, IDS_MI_HELP_CLI, L"F1");
    item(help, CmdReport, IDS_MI_REPORT);
    m.AddSeparator(help);
    item(help, CmdUpdateNow, IDS_MI_UPDATE_NOW);
    item(help, CmdUpdateAuto, IDS_MI_UPDATE_AUTO);
    m.AddSeparator(help);
    item(help, CmdAbout, IDS_MI_ABOUT);

    m_logMenu = m.CreatePopup();
    item(m_logMenu, CmdCopyLog, IDS_MI_COPY_LOG, L"Ctrl+C");
    item(m_logMenu, CmdClearLog, IDS_MI_CLEAR_LOG);
    m_sizeMenu = m.CreatePopup();
    sizes(m_sizeMenu);
    // An app in the apps panel: its "More" button, a right click, Shift+F10.
    m_appMenu = m.CreatePopup();
    item(m_appMenu, CmdAppOpen, IDS_MI_APP_OPEN, L"Enter");
    item(m_appMenu, CmdAppDesktop, IDS_MI_APP_DESKTOP);
    item(m_appMenu, CmdAppFinder, IDS_MI_APP_FINDER);
    item(m_appMenu, CmdAppShortcut, IDS_MI_APP_SHORTCUT);
    item(m_appMenu, CmdAppCopy, IDS_MI_APP_COPY);
    m.AddSeparator(m_appMenu);
    item(m_appMenu, CmdAppRemove, IDS_MI_APP_REMOVE, L"Del");
    m.AddSeparator(m_appMenu);
    item(m_appMenu, CmdAppsRefresh, IDS_MI_APPS_REFRESH);

    // The icon in the notification area: everything that does not need the window. ShowTrayMenu fills in the apps.
    m_trayMenu = m.CreatePopup();
    if (!m_newer.empty()) {
        m.AddItem(m_trayMenu, CmdUpdate, std::format(L"{}: {} {}…", Text::Get(IDS_BTN_UPDATE), Config::kAppTitle, m_newer));
        m.AddSeparator(m_trayMenu);
    }
    item(m_trayMenu, CmdShowPicture, IDS_MI_SHOW_MACOS);
    item(m_trayMenu, CmdFullScreen, IDS_MI_FULL_SCREEN, L"Alt+Enter");
    item(m_trayMenu, CmdShowWindow, IDS_MI_SHOW_WINDOW);
    m.AddSeparator(m_trayMenu);
    item(m_trayMenu, CmdStart, IDS_MI_START);
    item(m_trayMenu, CmdStop, IDS_MI_STOP);
    item(m_trayMenu, CmdRecovery, IDS_MI_RECOVERY);
    m.AddSeparator(m_trayMenu);
    m_trayYours = m.AddSubmenu(m_trayMenu, Text::Get(IDS_MI_YOUR_APPS));
    m_trayApples = m.AddSubmenu(m_trayMenu, Text::Get(IDS_MI_MACOS_APPS));
    item(m_trayMenu, CmdInstallApp, IDS_MI_INSTALL_APP);
    m.AddSeparator(m_trayMenu);
    machineChoices(m_trayMenu);
    m.AddSeparator(m_trayMenu);
    looks(m_trayMenu);
    item(m_trayMenu, CmdOpenFolder, IDS_MI_OPEN_FOLDER);
    item(m_trayMenu, CmdAbout, IDS_MI_ABOUT);
    m.AddSeparator(m_trayMenu);
    item(m_trayMenu, CmdTray, IDS_MI_TRAY_HIDE);
    item(m_trayMenu, CmdExit, IDS_MI_EXIT);

    RECT client{};
    GetClientRect(m_hwnd, &client);
    if (client.right > 0) Layout();  // the menu bar width depends on the language
}

void MainWindow::RebuildMenus() {
    m_menusStale = m_menuOpen;
    if (m_menusStale) return;
    m_menu.Reset();
    BuildMenus();
}

void MainWindow::ShowTrayMenu(POINT at) {
    constexpr std::size_t kRows = 24;  // of a column
    m_trayApps.clear();
    m_menu.Clear(m_trayYours);
    m_menu.Clear(m_trayApples);
    if (m_installed)
        for (std::size_t yours = 0, apples = 0; const Apps::App& app : Apps::Known(m_store.folder())) {
            if (app.id.empty() || m_trayApps.size() == kMostTrayApps) continue;
            std::size_t& row = app.apple ? apples : yours;
            m_menu.AddItem(
                app.apple ? m_trayApples : m_trayYours, static_cast<UINT>(CmdTrayAppFirst + m_trayApps.size()), app.name, {}, false, row && row % kRows == 0);
            ++row;
            m_trayApps.push_back(app.id);
        }
    for (int i = 0; i < GetMenuItemCount(m_trayMenu); ++i)  // empty ones do not open
        if (const HMENU apps = GetSubMenu(m_trayMenu, i); apps == m_trayYours || apps == m_trayApples)
            EnableMenuItem(m_trayMenu, static_cast<UINT>(i), MF_BYPOSITION | (GetMenuItemCount(apps) ? MF_ENABLED : MF_GRAYED));
    FollowPicture();  // a window that grew over it since tells nobody
    m_menu.SetText(m_trayMenu, CmdShowPicture, Text::Get(m_pictureSeen ? IDS_MI_HIDE_MACOS : IDS_MI_SHOW_MACOS));
    m_apps.Renew();           // for the next time
    SetForegroundWindow(m_hwnd);  // or the menu would not close when the person clicks elsewhere
    m_menu.TrackContext(m_hwnd, m_trayMenu, at, true);
}

void MainWindow::BuildAccelerators() {
    ACCEL keys[] = {
        {FVIRTKEY, VK_F5, CmdCheck},         {FVIRTKEY | FCONTROL, 'R', CmdStart},   {FVIRTKEY | FCONTROL | FSHIFT, 'R', CmdStop},
        {FVIRTKEY | FCONTROL, 'Q', CmdExit}, {FVIRTKEY | FCONTROL, 'L', CmdViewLog}, {FVIRTKEY, VK_F1, CmdHelpCli},
        {FVIRTKEY | FCONTROL, 'O', CmdInstallApp}, {FVIRTKEY | FCONTROL, 'P', CmdApps}, {FVIRTKEY | FALT, VK_RETURN, CmdFullScreen},
    };
    m_accel.reset(CreateAcceleratorTableW(keys, static_cast<int>(std::size(keys))));
}

// Enabled / checked state of every item of `menu`, from the same rules as the buttons.
void MainWindow::ApplyMenuState(HMENU menu) const {
    const bool automatic = Text::Automatic();
    const std::wstring language = Text::Current();
    const ThemeMode theme = GetThemeMode();
    for (int i = 0; i < GetMenuItemCount(menu); ++i) {
        const UINT id = GetMenuItemID(menu, i);
        if (id == static_cast<UINT>(-1) || id == 0) continue;  // separator or submenu
        EnableMenuItem(menu, id, MF_BYCOMMAND | (Can(id) ? MF_ENABLED : MF_GRAYED));
        bool checked = false;
        if (id == CmdLanguageAuto) checked = automatic;
        else if (id >= CmdLanguageFirst && id <= CmdLanguageLast) checked = !automatic && m_languages[id - CmdLanguageFirst].code == language;
        else if (id >= CmdMemoryFirst && id <= CmdMemoryLast)
            checked = !m_store.memoryAuto() && m_store.memoryMb() == kMemorySizesGb[id - CmdMemoryFirst] * 1024;
        else if (id >= CmdProcessorsFirst && id <= CmdProcessorsLast)
            checked = !m_store.processorsAuto() && m_store.processors() == kProcessorCounts[id - CmdProcessorsFirst];
        else if (id >= CmdDiskFirst && id <= CmdDiskLast) checked = m_most == static_cast<std::uint64_t>(kDiskSizesGb[id - CmdDiskFirst]) << 30;
        else if (id == CmdMemoryAuto) checked = m_store.memoryAuto();
        else if (id == CmdProcessorsAuto) checked = m_store.processorsAuto();
        else if (id == CmdCardAuto) checked = m_store.card().empty();
        else if (id >= CmdCardFirst && id <= CmdCardLast) checked = m_cards[id - CmdCardFirst].id == m_store.card();
        else if (id == CmdViewLog) checked = m_logVisible;
        else if (id == CmdPreview) checked = m_wantsPreview || Installing();
        else if (id == CmdUpdateAuto) checked = Setup::Update::Automatic();
        else if (id == CmdApps) checked = m_apps.IsOpen();
        else if (id == CmdFullScreen) checked = Running() && Vmm::FillsScreen(m_machine.id());
        else if (id == CmdTakeFiles) checked = Apps::TakesFiles();
        else if (id == CmdAppsInStart) checked = Apps::InStart();
        else if (id == CmdClipboard) checked = m_store.clipboard();
        else if (id == CmdDrive) checked = m_store.drive();
        else if (id == CmdCamera) checked = m_store.camera();
        else if (id == CmdMicrophone) checked = m_store.microphone();
        else if (id == CmdLocation) checked = m_store.location();
        else if (id == CmdNotices) checked = m_store.notices();
        else if (id == CmdBluetooth) checked = m_store.bluetooth();
        else if (id == CmdCardReader) checked = m_store.cards();
        else if (id >= CmdUsbFirst && id <= CmdUsbLast) checked = std::ranges::contains(m_store.usb(), m_usb[id - CmdUsbFirst].id);
        else if (id == CmdCloseStops || id == CmdCloseKeeps) checked = m_store.keeps() == (id == CmdCloseKeeps);
        else if (id == CmdAtLogon) checked = Setup::AtLogon::On();
        else if (id == CmdTray) checked = m_tray.shown() && menu != m_trayMenu;
        else if (id >= CmdFolderReadOnly && id < CmdFolderRemove) checked = m_store.folders()[id - CmdFolderReadOnly].readOnly;
        else if (id == CmdThemeAuto) checked = theme == ThemeMode::Automatic;
        else if (id == CmdThemeLight) checked = theme == ThemeMode::Light;
        else if (id == CmdThemeDark) checked = theme == ThemeMode::Dark;
        else continue;
        CheckMenuItem(menu, id, MF_BYCOMMAND | (checked ? MF_CHECKED : MF_UNCHECKED));
    }
}

}  // namespace WM::Ui
