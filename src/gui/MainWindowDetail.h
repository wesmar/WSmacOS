// WSmacOS © 2026 Marek Wesołowski - wesmar
// Internal to the MainWindow*.cpp files: command identifiers, worker messages, layout constants.
#pragma once
#include "gui/AppsPanel.h"
#include "gui/Widgets.h"
#include "support/Text.h"
#include "vmm/Store.h"
#include <Windows.h>
#include <memory>
#include <string>
#include <utility>

namespace WM::Ui::MainWindowDetail {

inline constexpr wchar_t kClassName[] = L"WSmacOS.MainWindow";
inline constexpr wchar_t kTraySetting[] = L"TrayIcon", kTrayTold[] = L"TrayIconTold", kPreviewSetting[] = L"Preview";
inline constexpr UINT_PTR kAnimationTimer = 1;  // only while the bar moves
inline constexpr UINT_PTR kUsbTimer = 2;        // once, when the devices of the computer have settled

enum : UINT {
    WM_APP_LINE = WM_APP + 1,  // lParam: Vmm::MachineProcess::Line*
    WM_APP_REFRESHED,         // lParam: Vmm::Examined*
    WM_APP_MACHINE_ENDED,     // the machine's process is gone
    WM_APP_SETTINGS,          // a program has changed the settings
    WM_APP_OFFERED,           // files wait to be installed: MainWindow::Offer
    WM_APP_MENUS,             // the menus are to be built again, and none is open now
    WM_APP_REPORTED,          // lParam: Result<std::wstring>*
    WM_APP_PREVIEW,           // Preview: the picture of macOS came or went
    WM_APP_PICTURE,           // PictureWatch: the window of macOS may be seen now, or not any more
    WM_APP_UPDATE,            // wParam: whether the person asked; lParam: Result<std::wstring>*, a newer WSmacOS
    WM_APP_SCREENS_CHANGED,   // posted on a display change, once Windows has moved its windows
};

using Vmm::kDiskSizesGb, Vmm::kMemorySizesGb, Vmm::kProcessorCounts;
inline constexpr std::size_t kMostFolders = 16, kMostTrayApps = 400;

enum Command : UINT {
    CmdStart = 1000,
    CmdInstall,
    CmdStop,
    CmdCheck,
    CmdOpenFolder,
    CmdChangeFolder,
    CmdExit,
    CmdSizeMenu,  // the size "combo": memory and processors
    CmdViewLog,
    CmdCopyLog,
    CmdClearLog,
    CmdExpand,
    CmdSupport,  // "Donate", on the line of the menu bar
    CmdApps,     // beside it: the apps panel (gui/AppsPanel.h)
    CmdHelpCli,
    CmdReport,
    CmdAbout,
    CmdThemeAuto,
    CmdThemeLight,
    CmdThemeDark,
    CmdClipboard,
    CmdRecovery,
    CmdTray,
    CmdShowWindow,
    CmdShowPicture,
    CmdFolderAdd,
    CmdRemove,
    CmdCamera,
    CmdBluetooth,
    CmdCardReader,
    CmdCloseStops,
    CmdCloseKeeps,  // what the window of macOS does when it is closed
    CmdMove,
    CmdDiskFirst,
    CmdDiskLast = CmdDiskFirst + static_cast<UINT>(std::size(kDiskSizesGb)) - 1,  // Machine > Disk of macOS
    CmdInstallApp,
    CmdTakeFiles,
    CmdAppsInStart,
    CmdAppOpen,
    CmdAppDesktop,
    CmdAppFinder,
    CmdAppShortcut,
    CmdAppCopy,
    CmdAppRemove,
    CmdAppsRefresh,  // the last seven: for the app selected in the panel
    CmdPreview,
    CmdUpdate,
    CmdUpdateNow,
    CmdUpdateAuto,
    CmdDrive,
    CmdMicrophone,
    CmdLocation,
    CmdNotices,
    CmdAtLogon,
    CmdFullScreen,
    CmdMemoryAuto = 1100,
    CmdMemoryFirst,
    CmdMemoryLast = CmdMemoryFirst + static_cast<UINT>(std::size(kMemorySizesGb)) - 1,
    CmdProcessorsAuto = 1120,
    CmdProcessorsFirst,
    CmdProcessorsLast = CmdProcessorsFirst + static_cast<UINT>(std::size(kProcessorCounts)) - 1,
    CmdCardAuto = 1130,
    CmdCardFirst,
    CmdCardLast = 1149,  // Machine > Graphics card: automatic, then one per card that can be used
    CmdLanguageAuto = 1150,
    CmdLanguageFirst,  // View > Language: automatic, then one per available language
    CmdLanguageLast = 1249,
    CmdFolderOpen = 1300,  // Shared folders: from each of these on one per folder
    CmdFolderReadOnly = CmdFolderOpen + static_cast<UINT>(kMostFolders),
    CmdFolderRemove = CmdFolderReadOnly + static_cast<UINT>(kMostFolders),
    CmdFolderEnd = CmdFolderRemove + static_cast<UINT>(kMostFolders),
    CmdNoUsb = 1360,
    CmdUsbFirst,
    CmdUsbLast = 1392,       // Devices for macOS: one per USB device
    CmdTrayAppFirst = 1400,  // the applications in the menu of the icon
    CmdTrayAppEnd = CmdTrayAppFirst + static_cast<UINT>(kMostTrayApps),
};
static_assert(CmdFolderEnd <= CmdNoUsb && CmdUsbLast < CmdTrayAppFirst && CmdRecovery < CmdMemoryAuto);
inline constexpr int kIdLog = 2001, kIdApps = 2002;

inline constexpr std::pair<UINT, AppAction> kAppActions[] = {
    {CmdAppOpen, AppAction::Open},     {CmdAppDesktop, AppAction::Desktop}, {CmdAppFinder, AppAction::Finder}, {CmdAppShortcut, AppAction::Shortcut},
    {CmdAppCopy, AppAction::CopyName}, {CmdAppRemove, AppAction::Remove}, {CmdAppsRefresh, AppAction::Refresh},
};

// The worker hands objects to the UI thread through the message queue. If posting fails
// (window already gone) the unique_ptr still owns the object and frees it.
template <class T>
void PostOwned(HWND hwnd, UINT message, std::unique_ptr<T> payload) {
    if (PostMessageW(hwnd, message, 0, reinterpret_cast<LPARAM>(payload.get()))) (void)payload.release();
}
template <class T>
std::unique_ptr<T> TakeOwned(LPARAM lParam) {
    return std::unique_ptr<T>(reinterpret_cast<T*>(lParam));
}

// Every button of the window: command, string, look. The "combo" gets its text at runtime.
struct ButtonSpec {
    UINT id;
    UINT text;  // string id, 0 = set later
    ButtonLook look;
};
inline const ButtonSpec kButtons[] = {
    {CmdSizeMenu, 0, {ButtonKind::Combo}},
    {CmdChangeFolder, IDS_BTN_CHANGE, {ButtonKind::Standard, Icon::Folder}},
    {CmdStop, IDS_BTN_STOP, {ButtonKind::Standard, Icon::Stop}},
    // One place for what comes next: macOS is installed, then started, then looked at.
    {CmdInstall, IDS_BTN_INSTALL, {ButtonKind::Accent, Icon::Download}},
    {CmdStart, IDS_BTN_START, {ButtonKind::Accent, Icon::Play}},
    {CmdShowPicture, IDS_MI_SHOW_MACOS, {ButtonKind::Accent, Icon::Screen}},
    {CmdExpand, IDS_BTN_LOG, {ButtonKind::Expander, 0, false}},
    {CmdApps, IDS_BTN_APPS, {ButtonKind::Standard, Icon::AllApps}},
    {CmdUpdate, IDS_BTN_UPDATE, {ButtonKind::Accent, Icon::Download}},  // beside it, only while there is a newer WSmacOS
    // A quiet button: its heart is grey like the other icons and turns pink only under the mouse.
    {CmdSupport, IDS_BTN_SUPPORT, {ButtonKind::Standard, Icon::HeartFill, false, false, {}, {}, {}, Color::Support}},
};

inline constexpr UINT kNext[] = {CmdInstall, CmdStart, CmdShowPicture};  // those that share the place

constexpr UINT PartName(Vmm::Part::Id id) {
    return id == Vmm::Part::Id::Drivers ? IDS_PART_DRIVERS : id == Vmm::Part::Id::SystemDisk ? IDS_PART_SYSTEM : IDS_PART_GRAPHICS;
}

// Layout, in DIP (scaled with the window DPI).
inline constexpr float kMargin = 12, kPad = 14, kButtonW = 120, kButtonH = 30, kRowH = 26, kGap = 8;
inline constexpr float kBarH = 28, kLogH = 180, kRadius = 8;
// The apps panel: a share of the window, within bounds.
inline constexpr float kAppsShare = 0.31f, kAppsMinW = 320, kAppsMaxW = 440;
inline constexpr float kLogMinH = 110;  // the log's height in the smallest window that shows it
// Inside the cards.
inline constexpr float kTitleH = 30, kMetaH = 20, kHeaderH = 22, kHintH = 26, kSystemRowH = 40, kComponentRowH = 40;

}  // namespace WM::Ui::MainWindowDetail
