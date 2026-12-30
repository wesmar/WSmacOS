// WSmacOS © 2026 Marek Wesołowski - wesmar
// Main window: compact, Per-Monitor-V2 aware, Mica backdrop, every action also in the menus.
//
//   macOS card       what is installed, the folder of the virtual machine, its size and the main buttons
//   This PC          whether Windows, the processor and Hyper-V can run macOS
//   Components       every part the machine is made of, and whether it is there
//   Log              expandable, timestamped
//   Apps panel       a card beside the others at the right, the window grows for it: the apps of macOS (gui/AppsPanel.h)
#pragma once
#include "gui/Accessibility.h"
#include "gui/AppsPanel.h"
#include "gui/Menus.h"
#include "gui/PictureWatch.h"
#include "gui/Preview.h"
#include "setup/AtLogon.h"
#include "setup/Identity.h"
#include "setup/Update.h"
#include "gui/Theme.h"
#include "gui/Tooltip.h"
#include "gui/TrayIcon.h"
#include "gui/Widgets.h"
#include "support/Handle.h"
#include "support/Settings.h"
#include "support/Text.h"
#include "usb/Inventory.h"
#include "vmm/Capabilities.h"
#include "vmm/MachineProcess.h"
#include "vmm/Store.h"
#include <ShObjIdl.h>
#include <filesystem>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace WM::Ui {

class MainWindow : private Access::Content {
public:
    explicit MainWindow(HINSTANCE instance) : m_instance(instance) {}
    MainWindow(const MainWindow&) = delete;
    MainWindow& operator=(const MainWindow&) = delete;

    // true: the window is up; false: another WSmacOS window was brought forward instead;
    // error: why the window could not be created.
    // `open`: only the icon in the notification area shows, and macOS starts with this application open.
    Result<bool> Create(int showCommand, const std::optional<std::wstring>& open = {});
    int Run();  // message loop
    // Files that the person opened in Windows, to install in macOS, once this computer has been examined.
    void Offer(std::vector<std::filesystem::path> files);
    // For a window that is open already in another process. False: there is none.
    enum class Tell : ULONG_PTR { Offer = 0x4D41434F, Open };  // files to offer; an app of macOS to open
    static bool TellOpenWindow(Tell what, const std::vector<std::wstring>& items);
    static void CloseOpenWindow();

private:
    static LRESULT CALLBACK Proc(HWND, UINT, WPARAM, LPARAM);
    LRESULT Handle(UINT, WPARAM, LPARAM);

    // Layout, placement and painting (MainWindowLayout.cpp)
    void OnCreate();
    void Layout();
    void Paint();
    void PaintMachineCard(Canvas& c);
    void PaintSystemCard(Canvas& c);
    void PaintComponentsCard(Canvas& c);
    void PaintPreviewCard(Canvas& c);  // in its place
    [[nodiscard]] D2D1_RECT_F PreviewRect() const;
    [[nodiscard]] float ContentHeight(bool withLog) const;  // DIP
    [[nodiscard]] float ButtonWidth() const;
    void SetLogVisible(bool visible, bool resizeWindow);
    [[nodiscard]] float AppsWidth(float client) const;  // the apps panel's width in a client area this wide
    void FitApps(bool open);
    void RestorePlacement(int showCommand);
    void KeepOnScreen();
    void SavePlacement();
    void Reveal();  // also from the notification area, and to the front
    void Close();   // macOS may stay, with our icon

    // Menus (MainWindowMenus.cpp)
    void BuildMenus();
    void BuildAccelerators();
    void RebuildMenus();  // when none is open
    void ShowTrayMenu(POINT at);
    [[nodiscard]] std::uint32_t MemoryNow() const;  // of the running macOS, in MB
    void UpdateTray();
    void ApplyMenuState(HMENU menu) const;

    // State and commands (MainWindowState.cpp)
    void Refresh();  // examines this computer on a worker thread
    void OnRefreshed(Vmm::Examined examined);
    void ListUsb();
    void GiveUsb(UINT command);
    void OnLine(Vmm::MachineProcess::Line line);
    void UpdateControls();
    [[nodiscard]] bool Can(UINT command) const;
    [[nodiscard]] bool Installing() const { return m_machine.running() && !m_errand && !m_installed; }
    [[nodiscard]] bool Running() const { return m_machine.running() && !m_errand && m_installed; }  // macOS does
    [[nodiscard]] UINT StateOf(const Vmm::Part& part) const;  // in words
    [[nodiscard]] bool Waiting() const { return m_refreshing || (Installing() && !m_percent); }  // the bar moves
    [[nodiscard]] bool Able() const;  // nothing on this computer keeps macOS from running
    void SetStatus(Level level, std::wstring text, bool announce = true);
    void StatusFromState();
    void Animate();  // the bar, while it moves and shows
    void Log(Level level, std::wstring text);
    void OnCommand(UINT id);
    // The process that installs or runs macOS, with the arguments of the command line.
    bool FindMachine();
    bool Launch(std::vector<std::wstring> arguments, const std::string& input);
    void InstallSystem();
    void AskForNumbers(Setup::Numbers& numbers);
    void RemoveSystem();
    // `open`: an app of macOS that opens then.
    void StartMachine(bool recovery = false, const std::wstring& open = {}, bool hidden = false);
    void PickApps();
    void TakeOffer();
    bool OnTold(const COPYDATASTRUCT& data);
    void OpenApp(const std::wstring& what);
    [[nodiscard]] AppsPanel::Hooks AppsHooks();
    void StopMachine(bool leave = false);
    void OnMachineEnded();
    void OnStays();  // macOS was asked to turn off, and a program in it has not ended
    std::optional<std::filesystem::path> PickFolder(UINT title) const;
    void ChangeFolder();
    void MoveSystem();
    void UpdateProgram();
    void OnUpdate(const Result<std::wstring>& version, bool asked);
    void GrowDisk(std::uint32_t gigabytes);
    void SetMemory(std::uint32_t megabytes);
    void SetProcessors(std::uint32_t count);
    void SetCard(UINT command);
    void ShareFolder();
    void SetPreview(bool on);
    void FollowPicture();  // "Show macOS" or "Hide macOS"
    void FollowPreview();  // an installation shows it always, macOS when the user wants it
    void OnFolder(UINT command);
    void SaveFolders(std::vector<Share::Wanted> folders, const std::wstring& told);
    void SetLanguage(UINT command);
    void ApplyLanguage();
    void ApplyTheme();
    void ShowCommandLineHelp();
    void ShowAbout();
    void SaveReport();
    void OnReported(const Result<std::wstring>& file);
    [[nodiscard]] std::wstring MetaText() const;
    [[nodiscard]] std::wstring InstalledText() const;
    [[nodiscard]] std::wstring MachineText() const;

    // Screen readers (MainWindowAccess.cpp)
    void AccessElements(std::vector<Access::Element>& out) override;
    void AccessAction(int id, Access::Action action, const std::wstring& value) override;
    void DescribeButtons();
    void Announce(Level level, const std::wstring& text) const;

    HINSTANCE m_instance;
    HWND m_hwnd = nullptr;
    HWND m_focusBefore = nullptr;  // the child that had the keyboard when the window was left
    Fonts m_fonts;
    Tooltip m_tips{m_fonts};  // the whole text of what the cards show cut short
    MenuBar m_menu{m_fonts};
    HMENU m_logMenu = nullptr, m_sizeMenu = nullptr, m_appMenu = nullptr, m_trayMenu = nullptr, m_trayYours = nullptr, m_trayApples = nullptr;
    bool m_menuOpen = false, m_menusStale = false;
    TrayIcon m_tray;
    std::vector<std::wstring> m_trayApps;  // the identifiers behind its commands
    std::vector<Text::Language> m_languages;
    AccelHandle m_accel;
    IconHandle m_icon, m_smallIcon;
    LogView m_log{m_fonts};
    std::unordered_map<UINT, ButtonLook> m_looks;
    Access::Window m_access;

    // Layout (client pixels)
    D2D1_RECT_F m_machineCard{}, m_systemCard{}, m_componentsCard{}, m_logCard{};
    D2D1_RECT_F m_titleRect{}, m_metaRect{}, m_rowSize{}, m_rowFolder{}, m_rowDisk{}, m_progressRect{}, m_statusRect{};
    float m_labelWidth = 0;
    bool m_trackingMouse = false;

    // What is known
    std::optional<std::vector<Vmm::Capability>> m_capabilities;  // none until examined
    std::vector<Gpu::Card> m_cards;  // those that can be used
    std::vector<Usb::Found> m_usb;   // what is plugged in, as the menus list it
    Vmm::Store m_store;                                          // the folder with the machine's parts
    std::vector<Vmm::Part> m_parts;
    std::wstring m_version;        // of the macOS there
    bool m_refreshing = false, m_reporting = false;
    std::uint64_t m_most = 0;      // that the disk of macOS can hold, as last seen while macOS was off
    bool m_wantsPreview = false;
    std::wstring m_notified;       // what the icon said last
    std::uint32_t m_memoryNow = 0;  // MB, what the status line speaks of
    std::wstring m_newer;          // the version of WSmacOS that is out, empty: none
    UINT m_errand = 0;             // the process of the machine does this (its text) instead of running macOS
    bool m_installed = false;      // in the folder; false also while the installation runs
    std::optional<int> m_percent;  // of the installation, once its process has told

    // View state
    bool m_logVisible = false;
    std::size_t m_unread = 0;
    Level m_statusLevel = Level::Info;
    std::wstring m_status;
    ULONGLONG m_animStart = 0;

    std::jthread m_worker, m_reporter;
    Vmm::MachineProcess m_machine;  // the running machine, a process of its own

    PictureWatch m_pictureWatch;
    bool m_pictureSeen = false;  // as the button says
    Preview m_preview;
    float m_previewBottom = 0;
    AppsPanel m_apps{m_fonts, AppsHooks()};
    std::vector<std::filesystem::path> m_offered;
    std::vector<std::wstring> m_openFirst;  // apps of macOS, once this computer has been examined
    bool m_leaving = false;    // the program ends with macOS
    std::wstring m_stays;      // the program in macOS that did not end, as last told
    bool m_asksStop = false;   // whether to turn macOS off: the question is open
    std::optional<Settings::Watch> m_watch;
    std::optional<Setup::Update::Checks> m_checks;
    int m_appsWidth = 0;                // as laid out, 0 while the panel is closed
    int m_appsGrowth = 0;               // what the window grew by when the panel opened (0: it could not)
    RECT m_beforeApps{}, m_withApps{};  // the window before and after that: untouched, it goes back exactly
};

}  // namespace WM::Ui
