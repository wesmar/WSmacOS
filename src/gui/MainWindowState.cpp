// WSmacOS © 2026 Marek Wesołowski - wesmar
// Main window: what is known about this computer and the machine, what is possible right now,
// status, log and commands.
#include "app/Cli.h"
#include "app/Help.h"
#include "guest/Commands.h"
#include "apps/FileTypes.h"
#include "apps/Shortcut.h"
#include "gui/Dialogs.h"
#include "gui/MainWindow.h"
#include "gui/MainWindowDetail.h"
#include "setup/Disks.h"
#include "setup/Installer.h"
#include "setup/Relocation.h"
#include "setup/Removal.h"
#include "support/Browser.h"
#include "support/Child.h"
#include "support/Config.h"
#include "support/Settings.h"
#include "vmm/Picture.h"
#include <shellapi.h>
#include <ShlObj.h>
#define SECURITY_WIN32
#include <security.h>
#include <algorithm>
#include <format>
#include <iterator>
#include <utility>

#pragma comment(lib, "secur32.lib")

namespace WM::Ui {
using namespace MainWindowDetail;

namespace {

// Of the person who uses Windows: "Jane Doe", or the name of the account when there is no other.
std::wstring PersonName() {
    wchar_t name[256]{};
    ULONG length = static_cast<ULONG>(std::size(name));
    if (GetUserNameExW(NameDisplay, name, &length) && length) return {name, length};
    DWORD size = static_cast<DWORD>(std::size(name));
    return GetUserNameW(name, &size) && size ? std::wstring(name, size - 1) : std::wstring();
}

}  // namespace

void MainWindow::Refresh() {
    if (m_refreshing) return;
    m_refreshing = true;
    m_animStart = GetTickCount64();
    Animate();
    SetStatus(Level::Info, Text::Get(IDS_STATUS_READING));
    UpdateControls();
    m_worker = std::jthread([hwnd = m_hwnd, off = !m_machine.running()] {
        if (off) Usb::ReturnOthers({});  // a machine that crashed may have left some
        PostOwned(hwnd, WM_APP_REFRESHED, std::make_unique<Vmm::Examined>(Vmm::Examine()));
    });
}

void MainWindow::OnRefreshed(Vmm::Examined examined) {
    m_refreshing = false;
    m_capabilities = std::move(examined.capabilities);
    for (const Gpu::Card& card : examined.cards)
        if (!card.usable()) Log(Level::Info, Text::Format(IDS_LOG_CARD_LACKS, card.name, card.lacks.front()));
    std::erase_if(examined.cards, [](const Gpu::Card& card) { return !card.usable(); });
    const bool others = !std::ranges::equal(m_cards, examined.cards, {}, &Gpu::Card::id, &Gpu::Card::id);
    m_cards = std::move(examined.cards);
    if (others) RebuildMenus();
    ListUsb();
    for (const Vmm::Capability& item : *m_capabilities)
        if (item.level == Level::Error) Log(Level::Error, item.name + L": " + item.detail);
    UpdateControls();
    StatusFromState();
    m_access.ChildrenChanged();
    InvalidateRect(m_hwnd, nullptr, FALSE);
    if (m_installed) Apps::TakeFilesAtFirst();
    m_apps.ListInStart();
    if (!m_offered.empty()) PostMessageW(m_hwnd, WM_APP_OFFERED, 0, 0);
    for (const std::wstring& app : std::exchange(m_openFirst, {})) OpenApp(app);
}

void MainWindow::OnLine(Vmm::MachineProcess::Line line) {
    if (line.percent) {
        if (std::exchange(m_percent, line.percent) != line.percent) {
            UpdateControls();  // the disk grows meanwhile
            UpdateTray();
        }
        SetStatus(Level::Info, std::move(line.text), false);
        return;
    }
    const bool blocked = line.text == Text::Get(IDS_LOG_MICROPHONE_BLOCKED) || line.text == Text::Get(IDS_LOG_CAMERA_BLOCKED) ||
                         line.text == Text::Get(IDS_LOG_LOCATION_BLOCKED);
    if (line.level == Level::Error) SetStatus(line.level, line.text);
    else if (blocked) SetStatus(Level::Warning, line.text);
    // Each of these once as long as nobody opens the window: a program of macOS may try the microphone every second.
    if ((line.level == Level::Error || blocked) && !IsWindowVisible(m_hwnd) && std::exchange(m_notified, line.text) != line.text)
        m_tray.Notify(Config::kAppTitle, line.text);
    if (m_installed && line.text == Text::Get(IDS_LOG_ANSWERS)) m_apps.OnAnswers();
    Log(line.level, std::move(line.text));
}

bool MainWindow::Able() const {
    return m_capabilities && std::ranges::none_of(*m_capabilities, [](const Vmm::Capability& item) { return item.level == Level::Error; });
}

bool MainWindow::Can(UINT command) const {
    const bool running = m_machine.running();
    if (command >= CmdMemoryFirst && command <= CmdMemoryLast) {
        // Windows keeps 4 GB for itself.
        MEMORYSTATUSEX memory{sizeof memory};
        return !running && GlobalMemoryStatusEx(&memory) &&
               (static_cast<std::uint64_t>(kMemorySizesGb[command - CmdMemoryFirst]) + 4) << 30 <= memory.ullTotalPhys + (1ull << 30);
    }
    if (command >= CmdProcessorsFirst && command <= CmdProcessorsLast)
        return !running && kProcessorCounts[command - CmdProcessorsFirst] <= GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    if (command == CmdMemoryAuto || command == CmdProcessorsAuto) return !running;
    if (command >= CmdDiskFirst && command <= CmdDiskLast)
        return !running && m_installed && m_most && m_most <= static_cast<std::uint64_t>(kDiskSizesGb[command - CmdDiskFirst]) << 30;
    if (command >= CmdCardAuto && command <= CmdCardLast) return !running && !m_refreshing;
    for (const auto& [id, action] : kAppActions)
        if (id == command) return m_apps.Can(action);
    switch (command) {
    case CmdStart:
    case CmdRecovery:
    case CmdInstall:
        return !running && !m_refreshing && Able() && m_installed == (command != CmdInstall) &&
               std::ranges::all_of(m_parts, [](const Vmm::Part& part) { return part.present() || part.id == Vmm::Part::Id::SystemDisk; });
    case CmdStop: return running;
    case CmdMove: return !running && m_installed;
    case CmdShowPicture:
    case CmdFullScreen: return Running();
    case CmdFolderAdd: return m_store.folders().size() < kMostFolders;
    case CmdNoUsb: return false;
    case CmdPreview: return !Installing();
    case CmdUpdate: return !m_newer.empty();
    case CmdTakeFiles:
    case CmdAppsInStart: return m_installed;
    case CmdAtLogon: return m_installed && Setup::AtLogon::Possible();
    case CmdInstallApp: return Running() || (m_installed && Can(CmdStart));
    case CmdCheck: return !m_refreshing;
    case CmdRemove: return !running && Setup::Removable(m_store.folder());
    case CmdReport: return !m_reporting;
    case CmdChangeFolder:
    case CmdSizeMenu: return !running;
    case CmdOpenFolder: {
        std::error_code ignored;
        return std::filesystem::exists(m_store.folder(), ignored);
    }
    case CmdCopyLog:
    case CmdClearLog: return m_log.Count() > 0;
    default: return true;
    }
}

void MainWindow::UpdateControls() {
    if (!m_errand) {
        m_parts = m_store.Parts();
        m_installed = m_store.installed();
        m_version = m_installed ? m_store.version() : std::wstring();
        if (!m_machine.running()) m_most = m_installed ? Setup::MostOf(Vmm::Files(m_store.folder()).systemDisk) : 0;
    }
    const UINT next = !m_installed ? CmdInstall : Running() ? CmdShowPicture : CmdStart;
    const bool focused = std::ranges::contains(kNext, static_cast<UINT>(GetDlgCtrlID(GetFocus())));  // it stays in this place
    for (const UINT id : kNext) ShowWindow(GetDlgItem(m_hwnd, id), id == next ? SW_SHOWNA : SW_HIDE);
    m_looks[CmdInstall].kind = m_machine.running() ? ButtonKind::Standard : ButtonKind::Accent;
    SetWindowTextW(GetDlgItem(m_hwnd, CmdStop), Text::Get(Installing() || m_errand ? IDS_BTN_BREAK : IDS_BTN_STOP).c_str());
    SetWindowTextW(GetDlgItem(m_hwnd, CmdSizeMenu), Text::Format(IDS_MACHINE_SIZE, m_store.memoryMb() / 1024, m_store.processors()).c_str());
    for (const UINT id : {CmdSizeMenu, CmdChangeFolder, CmdStop, CmdStart, CmdInstall, CmdShowPicture}) {
        const HWND button = GetDlgItem(m_hwnd, static_cast<int>(id));
        const bool enable = Can(id);
        if ((IsWindowEnabled(button) != FALSE) != enable) {
            // Never disable the control that has the focus without moving the focus first.
            if (!enable && GetFocus() == button) SendMessageW(m_hwnd, WM_NEXTDLGCTL, 0, FALSE);
            EnableWindow(button, enable);
        }
        InvalidateRect(button, nullptr, FALSE);
    }
    FollowPicture();
    FollowPreview();
    if (focused && Can(next)) SetFocus(GetDlgItem(m_hwnd, static_cast<int>(next)));
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void MainWindow::FollowPicture() {
    const DWORD process = Running() ? m_machine.id() : 0;
    m_pictureWatch.Follow(process);
    m_pictureSeen = process && Vmm::PictureSeen(process);
    const HWND button = GetDlgItem(m_hwnd, CmdShowPicture);
    const std::wstring text = Text::Get(m_pictureSeen ? IDS_MI_HIDE_MACOS : IDS_MI_SHOW_MACOS);
    wchar_t now[128]{};
    if (std::wstring_view(now, static_cast<std::size_t>(GetWindowTextW(button, now, static_cast<int>(std::size(now))))) == text) return;
    m_looks[CmdShowPicture].kind = m_pictureSeen ? ButtonKind::Standard : ButtonKind::Accent;
    SetWindowTextW(button, text.c_str());
    InvalidateRect(button, nullptr, FALSE);
}

void MainWindow::FollowPreview() {
    const bool before = m_preview.shown();
    m_preview.Follow(Installing() || (m_wantsPreview && Running()) ? m_machine.id() : 0);
    if (m_preview.shown() == before) return;
    Layout();
    m_access.ChildrenChanged();
}

void MainWindow::SetStatus(Level level, std::wstring text, bool announce) {
    if (announce && (text != m_status || level != m_statusLevel)) Announce(level, text);
    m_statusLevel = level;
    m_status = std::move(text);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void MainWindow::StatusFromState() {
    m_memoryNow = MemoryNow();
    if (m_errand) SetStatus(Level::Info, Text::Get(m_errand));
    else if (Installing()) SetStatus(Level::Info, Text::Get(IDS_STATUS_INSTALLING));
    else if (m_machine.running() && m_memoryNow < m_store.memoryMb())
        SetStatus(Level::Warning, Text::Format(IDS_LOG_LESS_MEMORY, m_memoryNow / 1024, m_store.memoryMb() / 1024));
    else if (m_machine.running()) SetStatus(Level::Success, Text::Get(IDS_STATUS_RUNNING));
    else if (!Able()) SetStatus(Level::Error, Text::Get(IDS_STATUS_UNABLE));
    else if (!Can(CmdStart) && !Can(CmdInstall)) SetStatus(Level::Warning, Text::Get(IDS_STATUS_PARTS));
    else SetStatus(Level::Info, Text::Get(m_installed ? IDS_STATUS_READY : IDS_STATUS_ABSENT));
    Animate();
    UpdateTray();
}

// Less than what was chosen, on a day when Windows needs much of it.
std::uint32_t MainWindow::MemoryNow() const {
    const DWORD given = Settings::ReadDword(Vmm::kMemoryGiven, 0);
    return m_machine.running() && !Installing() && given ? std::min<std::uint32_t>(given, m_store.memoryMb()) : m_store.memoryMb();
}

// Nobody pays for a movement that nobody sees.
void MainWindow::Animate() {
    if (Waiting() && IsWindowVisible(m_hwnd) && !IsIconic(m_hwnd)) SetTimer(m_hwnd, kAnimationTimer, 15, nullptr);
    else KillTimer(m_hwnd, kAnimationTimer);
}

void MainWindow::Log(Level level, std::wstring text) {
    m_log.Append(level, std::move(text));
    if (m_logVisible) return;
    ++m_unread;
    m_looks[CmdExpand].badge = m_unread > 99 ? std::wstring(L"99+") : std::to_wstring(m_unread);
    InvalidateRect(GetDlgItem(m_hwnd, CmdExpand), nullptr, FALSE);
}

std::wstring MainWindow::MetaText() const { return m_version.empty() ? Text::Get(IDS_MACHINE_META) : Text::Format(IDS_MACHINE_VERSION, m_version); }
std::wstring MainWindow::InstalledText() const {
    return Text::Get(
        m_errand              ? m_errand
        : Installing()        ? IDS_MACHINE_INSTALLING
        : m_machine.running() ? IDS_MACHINE_RUNNING
        : m_installed         ? IDS_MACHINE_OFF
                              : IDS_MACHINE_ABSENT);
}

UINT MainWindow::StateOf(const Vmm::Part& part) const {
    if (!part.present()) return IDS_PART_MISSING;
    if (part.id != Vmm::Part::Id::SystemDisk || m_installed) return IDS_PART_READY;
    return Installing() ? IDS_MACHINE_INSTALLING : IDS_MACHINE_ABSENT;
}

std::wstring MainWindow::MachineText() const {
    for (const Vmm::Part& part : m_parts)
        if (part.id == Vmm::Part::Id::SystemDisk && part.present()) return Text::Format(IDS_DISK_USED, part.path.filename().wstring(), FormatBytes(part.bytes));
    return Text::Get(IDS_DISK_NONE);
}

// ---------------------------------------------------------------------------
// Notification area
// ---------------------------------------------------------------------------
void MainWindow::Reveal() {
    m_notified.clear();
    ShowWindow(m_hwnd, IsIconic(m_hwnd) ? SW_RESTORE : SW_SHOW);
    SetForegroundWindow(m_hwnd);
}

void MainWindow::Close() {
    if (!m_tray.shown() || !m_machine.running()) {
        DestroyWindow(m_hwnd);  // macOS runs in a process of its own; the next window finds it
        return;
    }
    ShowWindow(m_hwnd, SW_HIDE);
    if (Settings::ReadDword(kTrayTold, 0)) return;
    Settings::WriteDword(kTrayTold, 1);
    m_tray.Notify(Text::Get(IDS_TRAY_STILL_HERE), Text::Get(IDS_TRAY_STILL_TEXT));
}

void MainWindow::UpdateTray() {
    std::wstring tip = std::wstring(Config::kAppTitle) + L"\n";
    if (Installing() || m_errand)
        tip += Text::Get(m_errand ? m_errand : IDS_TRAY_INSTALLING) + (m_percent ? std::format(L": {}%", *m_percent) : std::wstring());
    else tip += Text::Get(m_machine.running() ? IDS_TRAY_RUNNING : m_installed ? IDS_TRAY_OFF : IDS_STATUS_ABSENT);
    if (m_machine.running() && !m_errand) tip += L"\n" + Text::Format(IDS_MACHINE_SIZE, MemoryNow() / 1024, m_store.processors());
    if (!m_newer.empty()) tip += L"\n" + Text::Format(IDS_UPDATE_FOUND, m_newer);
    m_tray.SetTip(tip);
    m_tray.SetDot(!m_newer.empty());
}

// ---------------------------------------------------------------------------
// Commands
// ---------------------------------------------------------------------------
void MainWindow::OnCommand(UINT id) {
    if (!Can(id)) return;
    if (id >= CmdMemoryFirst && id <= CmdMemoryLast) return SetMemory(kMemorySizesGb[id - CmdMemoryFirst] * 1024);
    if (id >= CmdProcessorsFirst && id <= CmdProcessorsLast) return SetProcessors(kProcessorCounts[id - CmdProcessorsFirst]);
    if (id >= CmdDiskFirst && id <= CmdDiskLast) return GrowDisk(kDiskSizesGb[id - CmdDiskFirst]);
    if (id == CmdMemoryAuto) return SetMemory(0);
    if (id == CmdProcessorsAuto) return SetProcessors(0);
    if (id >= CmdCardAuto && id <= CmdCardLast) return SetCard(id);
    if (id >= CmdLanguageAuto && id <= CmdLanguageLast) return SetLanguage(id);
    if (id >= CmdFolderOpen && id < CmdFolderEnd) return OnFolder(id);
    if (id >= CmdUsbFirst && id <= CmdUsbLast) return GiveUsb(id);
    if (id >= CmdTrayAppFirst && id < CmdTrayAppFirst + m_trayApps.size()) return OpenApp(m_trayApps[id - CmdTrayAppFirst]);
    switch (id) {
    case CmdStart: StartMachine(); break;
    case CmdRecovery: StartMachine(true); break;
    case CmdInstall: InstallSystem(); break;
    case CmdStop: StopMachine(); break;
    case CmdRemove: RemoveSystem(); break;
    case CmdCheck: Refresh(); break;
    case CmdOpenFolder: ShellExecuteW(m_hwnd, L"open", m_store.folder().c_str(), nullptr, nullptr, SW_SHOWNORMAL); break;
    case CmdChangeFolder: ChangeFolder(); break;
    case CmdMove: MoveSystem(); break;
    case CmdExit:  // unlike the X of the window, which leaves macOS running
        if (!m_machine.running()) DestroyWindow(m_hwnd);
        else StopMachine(true);
        break;
    case CmdShowWindow: Reveal(); break;
    case CmdShowPicture:  // what its text says
        if (m_pictureSeen && Vmm::HidePicture(m_machine.id())) Log(Level::Info, Text::Get(IDS_LOG_KEEPS));
        else if (!Vmm::ShowPicture(m_machine.id())) SetStatus(Level::Info, Text::Get(IDS_STATUS_BLIND));
        break;
    case CmdFullScreen:
        if (!Vmm::FillScreen(m_machine.id())) SetStatus(Level::Info, Text::Get(IDS_STATUS_BLIND));
        break;
    case CmdTray:
        m_tray.Show(!m_tray.shown());
        Settings::WriteDword(kTraySetting, m_tray.shown());
        if (m_tray.shown()) UpdateTray();
        else if (!IsWindowVisible(m_hwnd)) Reveal();  // or nothing of us would be left to see
        break;
    case CmdFolderAdd: ShareFolder(); break;
    case CmdSizeMenu: {
        RECT r{};
        GetWindowRect(GetDlgItem(m_hwnd, CmdSizeMenu), &r);
        m_menu.TrackContext(m_hwnd, m_sizeMenu, {r.left, r.bottom + m_fonts.S(2)});
        break;
    }
    case CmdViewLog:
    case CmdExpand: SetLogVisible(!m_logVisible, true); break;
    case CmdCopyLog: CopyToClipboard(m_hwnd, m_log.Text()); break;
    case CmdClearLog: m_log.Clear(); break;
    case CmdThemeAuto:
    case CmdThemeLight:
    case CmdThemeDark:
        SetThemeMode(id == CmdThemeAuto ? ThemeMode::Automatic : id == CmdThemeLight ? ThemeMode::Light : ThemeMode::Dark);
        ApplyTheme();
        break;
    case CmdCloseStops:
    case CmdCloseKeeps: m_store.SetKeeps(id == CmdCloseKeeps); break;
    case CmdClipboard: m_store.SetClipboard(!m_store.clipboard()); break;
    case CmdDrive: m_store.SetDrive(!m_store.drive()); break;
    case CmdCamera: m_store.SetCamera(!m_store.camera()); break;
    case CmdMicrophone: m_store.SetMicrophone(!m_store.microphone()); break;
    case CmdLocation: m_store.SetLocation(!m_store.location()); break;
    case CmdNotices: m_store.SetNotices(!m_store.notices()); break;
    case CmdBluetooth: m_store.SetBluetooth(!m_store.bluetooth()); break;
    case CmdCardReader: m_store.SetCards(!m_store.cards()); break;
    case CmdApps: m_apps.Open(!m_apps.IsOpen()); break;
    case CmdUpdate: UpdateProgram(); break;
    case CmdUpdateNow:
        SetStatus(Level::Info, Text::Get(IDS_UPDATE_ASKING));
        m_checks->Now();
        break;
    case CmdUpdateAuto: Setup::Update::SetAutomatic(!Setup::Update::Automatic()); break;
    case CmdPreview:
        m_wantsPreview = !m_wantsPreview;
        Settings::WriteDword(kPreviewSetting, m_wantsPreview);
        FollowPreview();
        break;
    case CmdInstallApp:
        Reveal();
        PickApps();
        break;
    case CmdTakeFiles:
        if (const auto done = Apps::TakeFiles(!Apps::TakesFiles()); !done) SetStatus(Level::Error, done.error());
        break;
    case CmdAppsInStart:
        Apps::SetInStart(!Apps::InStart());
        m_apps.ListInStart();
        break;
    case CmdAtLogon: {
        const bool on = !Setup::AtLogon::On();
        if (const auto done = Setup::AtLogon::Set(on); !done) SetStatus(Level::Error, done.error());
        else if (on) Log(Level::Info, Text::Get(IDS_LOG_AT_LOGON));
        break;
    }
    case CmdSupport: OpenInBrowser(Config::kSupportUrl); break;
    case CmdHelpCli: ShowCommandLineHelp(); break;
    case CmdReport: SaveReport(); break;
    case CmdAbout: ShowAbout(); break;
    default:
        for (const auto& [command, action] : kAppActions)
            if (command == id) m_apps.Run(action);
        break;
    }
}

bool MainWindow::FindMachine() {
    if (m_machine.running() || !m_machine.Find([hwnd = m_hwnd] { PostMessageW(hwnd, WM_APP_MACHINE_ENDED, 0, 0); })) return false;
    if (KernelHandle(OpenEventW(SYNCHRONIZE, FALSE, Vmm::kErrandEvent))) m_errand = IDS_MOVE_DOING;
    return true;
}

bool MainWindow::Launch(std::vector<std::wstring> arguments, const std::string& input) {
    const UINT errand = arguments.front() == L"move" ? IDS_MOVE_DOING : arguments.front() == L"update" ? IDS_UPDATE_DOING : 0;
    arguments.insert(arguments.begin(), Cli::kForWindow);
    m_percent.reset();
    const auto started = m_machine.Start(
        arguments, input,
        [hwnd = m_hwnd](Vmm::MachineProcess::Line line) { PostOwned(hwnd, WM_APP_LINE, std::make_unique<Vmm::MachineProcess::Line>(std::move(line))); },
        [hwnd = m_hwnd] { PostMessageW(hwnd, WM_APP_MACHINE_ENDED, 0, 0); });
    if (!started) {
        Log(Level::Error, started.error());
        SetStatus(Level::Error, started.error());
        return false;
    }
    m_errand = errand;
    UpdateControls();
    StatusFromState();
    return true;
}

void MainWindow::StartMachine(bool recovery, const std::wstring& open, bool hidden) {
    std::vector<std::wstring> arguments{L"start"};
    if (recovery) arguments.push_back(L"--recovery");
    if (!open.empty()) arguments.insert(arguments.end(), {L"--open", open});
    if (hidden) arguments.push_back(L"--no-window");
    if (Launch(std::move(arguments), {})) Log(Level::Info, Text::Format(IDS_LOG_STARTING, m_store.memoryMb() / 1024, m_store.processors()));
}

// Of a Mac that the person has. Nobody needs to give any.
void MainWindow::AskForNumbers(Setup::Numbers& numbers) {
    static constexpr std::pair<const wchar_t*, UINT> kNumbers[]{
        {L"serial", IDS_NUMBERS_SERIAL}, {L"board", IDS_NUMBERS_BOARD}, {L"uuid", IDS_NUMBERS_UUID}, {L"mac", IDS_NUMBERS_MAC}};
    DialogSpec spec;
    spec.heading = Text::Get(IDS_NUMBERS_HEADING);
    spec.message = Text::Get(IDS_NUMBERS_MESSAGE);
    spec.width = 520;
    for (const auto& [name, label] : kNumbers) {
        const auto known = std::ranges::find(numbers, name, &Setup::Numbers::value_type::first);
        spec.fields.push_back({.label = Text::Get(label), .value = known == numbers.end() ? std::wstring() : known->second, .cue = {}});
    }
    spec.validate = [](const std::vector<std::wstring>& values) -> std::optional<std::wstring> {
        for (std::size_t i = 0; i < std::size(kNumbers); ++i)
            if (!values[i].empty() && !Setup::Identity().Put(kNumbers[i].first, values[i])) return Text::Format(IDS_NUMBERS_BAD, values[i]);
        return std::nullopt;
    };
    const DialogResult answer = RunDialog(m_hwnd, spec);
    if (answer.button != 1) return;
    numbers.clear();
    for (std::size_t i = 0; i < std::size(kNumbers); ++i)
        if (!answer.values[i].empty()) numbers.emplace_back(kNumbers[i].first, answer.values[i]);
}

void MainWindow::InstallSystem() {
    const std::wstring person = PersonName();
    DialogSpec spec;
    spec.heading = Text::Get(IDS_INSTALL_HEADING);
    spec.message = Text::Get(IDS_INSTALL_MESSAGE);
    spec.fields = {{.label = Text::Get(IDS_INSTALL_PERSON), .value = person, .cue = {}},
                   {.label = Text::Get(IDS_INSTALL_USER), .value = Setup::UserName(person), .cue = {}},
                   {.label = Text::Get(IDS_INSTALL_PASSWORD), .value = {}, .cue = {}, .secret = true},
                   {.label = Text::Get(IDS_INSTALL_REPEAT), .value = {}, .cue = {}, .secret = true}};
    spec.option = Text::Get(IDS_INSTALL_LOGIN);
    spec.optionNote = Text::Get(IDS_INSTALL_LOGIN_NOTE);
    spec.optionOn = true;
    spec.ok = Text::Get(IDS_INSTALL_AGREE);
    spec.extra = Text::Get(IDS_NUMBERS_BUTTON);
    spec.width = 520;
    spec.validate = [](const std::vector<std::wstring>& values) -> std::optional<std::wstring> {
        if (values[1].empty() || values[1] != Setup::UserName(values[1])) return Text::Get(IDS_INSTALL_BAD_USER);
        if (values[2].size() < Setup::kShortestPassword) return Text::Format(IDS_INSTALL_SHORT, Setup::kShortestPassword);
        if (values[2] != values[3]) return Text::Get(IDS_INSTALL_DIFFERENT);
        return std::nullopt;
    };
    Setup::Numbers numbers;
    DialogResult answer;
    while ((answer = RunDialog(m_hwnd, spec)).button == 2) {
        for (std::size_t i = 0; i < spec.fields.size(); ++i) spec.fields[i].value = answer.values[i];
        spec.optionOn = answer.option;
        AskForNumbers(numbers);
    }
    if (answer.button != 1) return;
    std::vector<std::wstring> arguments{L"install", L"--user", answer.values[1], L"--full-name", answer.values[0], L"--password", L"-"};
    for (const auto& [name, value] : numbers) arguments.insert(arguments.end(), {L"--" + name, value});
    if (!answer.option) arguments.push_back(L"--no-auto-login");
    if (Launch(std::move(arguments), ToUtf8(answer.values[2]) + "\n"))
        Log(Level::Info, Text::Get(IDS_STATUS_INSTALLING));
}

void MainWindow::RemoveSystem() {
    const std::filesystem::path& folder = m_store.folder();
    const std::wstring bytes = FormatBytes(Setup::Removable(folder));
    if (!Confirm(m_hwnd, Text::Get(IDS_REMOVE_HEADING), Text::Format(IDS_REMOVE_MESSAGE, bytes, folder.wstring()), Text::Get(IDS_REMOVE_OK), true)) return;
    const auto removed = Setup::Remove(folder);
    if (removed) m_apps.Open(false);
    UpdateControls();
    if (removed) StatusFromState();
    else SetStatus(Level::Error, removed.error());
    Log(removed ? Level::Success : Level::Error, removed ? Text::Format(IDS_LOG_REMOVED, bytes) : removed.error());
}

void MainWindow::MoveSystem() {
    auto folder = PickFolder(IDS_MOVE_TITLE);
    if (!folder) return;
    std::error_code ignored;
    if (!std::filesystem::is_empty(*folder, ignored)) *folder /= Config::kAppTitle;  // not between the files of somebody else
    const std::filesystem::path& from = m_store.folder();
    if (const auto can = Setup::CanMove(from, *folder); !can) return SetStatus(Level::Error, can.error());
    if (!Confirm(
            m_hwnd, Text::Get(IDS_MOVE_HEADING), Text::Format(IDS_MOVE_MESSAGE, FormatBytes(Setup::Removable(from)), from.wstring(), folder->wstring()),
            Text::Get(IDS_MOVE_OK)))
        return;
    Launch({L"move", folder->wstring()}, {});
}

void MainWindow::UpdateProgram() {
    if (!IsWindowVisible(m_hwnd)) Reveal();  // chosen in the menu of the icon
    if (!Setup::Update::CanInstall()) return OpenInBrowser(Setup::Update::Page().c_str());
    if (m_machine.running()) return SetStatus(Level::Warning, Text::Get(IDS_UPDATE_RUNNING));
    if (Confirm(m_hwnd, Text::Format(IDS_UPDATE_HEADING, m_newer), Text::Get(IDS_UPDATE_MESSAGE), Text::Get(IDS_BTN_UPDATE))) Launch({L"update", L"--yes"}, {});
}

void MainWindow::OnUpdate(const Result<std::wstring>& version, bool asked) {
    if (version && std::exchange(m_newer, *version) != *version) {
        RebuildMenus();
        UpdateTray();
        Layout();
        m_access.ChildrenChanged();
    }
    const Level level = !version ? Level::Error : version->empty() ? Level::Success : Level::Info;
    std::wstring told = !version ? version.error() : version->empty() ? Text::Get(IDS_UPDATE_NONE) : Text::Format(IDS_UPDATE_FOUND, *version);
    if (asked) SetStatus(level, told);
    else if (!IsWindowVisible(m_hwnd)) m_tray.Notify(Config::kAppTitle, told);
    Log(level, std::move(told));
}

void MainWindow::GrowDisk(std::uint32_t gigabytes) {
    if (m_most == static_cast<std::uint64_t>(gigabytes) << 30) return;
    const std::wstring size = FormatGigabytes(gigabytes);
    if (!Confirm(m_hwnd, Text::Format(IDS_GROW_HEADING, size), Text::Format(IDS_GROW_MESSAGE, size), Text::Get(IDS_GROW_OK)) || m_machine.running()) return;
    const auto grown = Setup::GrowSystemDisk(Vmm::Files(m_store.folder()).systemDisk, static_cast<std::uint64_t>(gigabytes) << 30);
    UpdateControls();
    const std::wstring told = grown ? Text::Format(IDS_LOG_GROWN, size) : grown.error();
    SetStatus(grown ? Level::Success : Level::Error, told);
    Log(grown ? Level::Success : Level::Error, told);
}

void MainWindow::StopMachine(bool leave) {
    if (m_errand) {  // nothing is lost by that, so nobody is asked
        m_leaving = leave;
        m_machine.Stop(false);
        return SetStatus(Level::Info, Text::Get(IDS_MOVE_STOPPING));
    }
    const bool installing = Installing();
    DialogSpec spec;
    spec.heading = Text::Get(installing ? IDS_BREAK_HEADING : IDS_STOP_HEADING);
    spec.message = Text::Get(installing ? IDS_BREAK_MESSAGE : IDS_STOP_MESSAGE);
    spec.ok = Text::Get(installing ? IDS_BTN_BREAK : IDS_BTN_STOP);
    if (!installing) spec.extra = Text::Get(IDS_BTN_CUT);
    m_asksStop = true;
    const int answer = RunDialog(m_hwnd, spec).button;
    m_asksStop = false;
    if (!m_machine.running()) {  // macOS was faster than the answer
        if (leave) DestroyWindow(m_hwnd);
        return;
    }
    if (!answer) return;
    m_leaving = leave;
    const bool cut = installing || answer == 2;
    m_machine.Stop(cut);
    SetStatus(Level::Info, Text::Get(installing ? IDS_STATUS_BREAKING : cut ? IDS_STATUS_STOPPING : IDS_STATUS_ASKED));
}

void MainWindow::OnMachineEnded() {
    if (const HWND question = GetWindow(m_hwnd, GW_ENABLEDPOPUP); m_asksStop && question && question != m_hwnd)
        PostMessageW(question, WM_CLOSE, 0, 0);                       // answered by itself
    if (const DWORD code = m_machine.code(); code >= 0x8000'0000u) {  // it had no chance to say anything
        std::wstring why = Text::Format(IDS_ERR_CRASHED, code);
        SetStatus(Level::Error, why);
        Log(Level::Error, std::move(why));
    }
    const bool again = m_machine.code() == Cli::kAgain;
    const bool installing = Installing(), failed = m_statusLevel == Level::Error;  // its last line said why
    if (failed) Log(Level::Info, Text::Get(IDS_REPORT_HINT));
    m_machine.Forget();
    m_percent.reset();
    const UINT errand = std::exchange(m_errand, 0);
    if (errand) m_store = Vmm::Store::Load();  // that process has changed the folder
    UpdateControls();
    if (!installing && !errand) Log(Level::Info, Text::Get(IDS_LOG_ENDED));
    if (!errand) m_apps.OnEnded();
    if (!failed) StatusFromState();
    if (!failed && errand)
        SetStatus(Level::Success, errand == IDS_MOVE_DOING ? Text::Format(IDS_MOVE_DONE, m_store.folder().wstring()) : Text::Get(IDS_UPDATE_STARTED));
    UpdateTray();
    if (installing && m_installed && !m_leaving && Can(CmdStart)) return StartMachine();  // what the user waits for
    if (again && !m_leaving && Can(CmdStart)) return StartMachine(false, Settings::Read(Cli::kAgainSetting));  // the same
    const bool hidden = !IsWindowVisible(m_hwnd);
    if (failed && (hidden || m_leaving)) Reveal();  // with the reason
    else if (hidden || m_leaving) DestroyWindow(m_hwnd);
    m_leaving = false;
}

void MainWindow::OnStays() {
    std::wstring program = Settings::Read(Vmm::kStaysSetting);
    if (program == m_stays) return;
    m_stays = std::move(program);
    if (m_stays.empty() || !m_machine.running()) return;
    m_leaving = false;
    if (m_stays == Vmm::kCancelled) return StatusFromState();
    SetStatus(Level::Warning, Text::Format(IDS_STAYS, m_stays));
}

AppsPanel::Hooks MainWindow::AppsHooks() {
    return {.log = [this](Level level, const std::wstring& text) {
                Log(level, text);
                if (level != Level::Info) SetStatus(level, text);
            },
            .pick = [this] { OnCommand(CmdInstallApp); },
            .menu = [this](POINT screen) { m_menu.TrackContext(m_hwnd, m_appMenu, screen); },
            .toggled = [this](bool open) {  // the panel starts closed in every session
                FitApps(open);
                const HWND button = GetDlgItem(m_hwnd, CmdApps);
                InvalidateRect(button, nullptr, FALSE);
                if (const Access::Window* access = ButtonAccessibility(button)) access->ToggleChanged(0, open);
                m_access.ChildrenChanged();
                // Closed while it had the keyboard: that goes to the button that opens it again.
                if (!open && (!GetFocus() || GetFocus() == m_apps.hwnd())) SetFocus(button);
            },
            .machine = [this] { return m_store.folder(); },
            .running = [this] { return Running(); },
            .start = [this](const std::wstring& open) {
                if (!Can(CmdStart)) StatusFromState();
                else StartMachine(false, open);
                return m_machine.running();
            }};
}

void MainWindow::Offer(std::vector<std::filesystem::path> files) {
    m_offered.insert(m_offered.end(), std::make_move_iterator(files.begin()), std::make_move_iterator(files.end()));
    if (!m_offered.empty() && !m_refreshing) PostMessageW(m_hwnd, WM_APP_OFFERED, 0, 0);
}

// From a shortcut or the menu of our icon. macOS starts with it, or the panel opens it when macOS listens. Empty: macOS alone,
// in the background (setup/AtLogon.h).
void MainWindow::OpenApp(const std::wstring& what) {
    if (!what.empty() && !Guest::CanOpen(what)) return;
    if (m_refreshing) {
        m_openFirst.push_back(what);
        return;
    }
    if (Running()) return what.empty() ? void() : m_apps.OpenApp(what);
    if (!Can(CmdStart)) {
        StatusFromState();
        return Reveal();
    }
    if (!what.empty()) Log(Level::Info, Text::Format(IDS_LOG_APP_OPEN, what));
    StartMachine(false, what, what.empty());
    if (!m_machine.running()) Reveal();  // the reason is there
}

// Asks, since any program can open a file.
void MainWindow::TakeOffer() {
    if (m_offered.empty()) return;
    const auto files = std::exchange(m_offered, {});
    Reveal();
    if (!Can(CmdInstallApp)) return StatusFromState();
    m_apps.Open(true);
    const std::wstring what = files.size() == 1 ? files.front().filename().wstring() : Text::Format(IDS_APPS_OFFER_SEVERAL, files.size());
    if (Confirm(m_hwnd, Text::Format(IDS_APPS_OFFER_HEADING, what), Text::Get(IDS_APPS_OFFER_TEXT), Text::Get(IDS_APPS_OFFER_OK))) m_apps.Install(files);
}

void MainWindow::PickApps() {
    ComPtr<IFileOpenDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(dialog.GetAddressOf())))) return;
    const std::wstring name = Text::Get(IDS_APPS_FILES);
    const COMDLG_FILTERSPEC filter[]{{name.c_str(), Apps::kInstallable}, {L"*.*", L"*.*"}};
    dialog->SetFileTypes(static_cast<UINT>(std::size(filter)), filter);
    DWORD options = 0;
    dialog->GetOptions(&options);
    dialog->SetOptions(options | FOS_FILEMUSTEXIST | FOS_FORCEFILESYSTEM | FOS_ALLOWMULTISELECT);
    dialog->SetTitle(Text::Get(IDS_APPS_PICK).c_str());
    ComPtr<IShellItemArray> items;
    DWORD count = 0;
    if (FAILED(dialog->Show(m_hwnd)) || FAILED(dialog->GetResults(items.GetAddressOf())) || FAILED(items->GetCount(&count))) return;
    std::vector<std::filesystem::path> files;
    for (DWORD i = 0; i < count; ++i) {
        ComPtr<IShellItem> item;
        PWSTR path = nullptr;
        if (FAILED(items->GetItemAt(i, item.GetAddressOf())) || FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) continue;
        files.emplace_back(path);
        CoTaskMemFree(path);
    }
    m_apps.Install(std::move(files));
}

std::optional<std::filesystem::path> MainWindow::PickFolder(UINT title) const {
    ComPtr<IFileOpenDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(dialog.GetAddressOf())))) return {};
    DWORD options = 0;
    dialog->GetOptions(&options);
    dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    dialog->SetTitle(Text::Get(title).c_str());
    ComPtr<IShellItem> item;
    PWSTR path = nullptr;
    if (FAILED(dialog->Show(m_hwnd)) || FAILED(dialog->GetResult(item.GetAddressOf())) || FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) return {};
    std::filesystem::path folder(path);
    CoTaskMemFree(path);
    return folder;
}

void MainWindow::ChangeFolder() {
    const auto folder = PickFolder(IDS_FOLDER_TITLE);
    if (!folder) return;
    m_store.SetFolder(*folder);
    UpdateControls();
    StatusFromState();
}

void MainWindow::SetMemory(std::uint32_t megabytes) {
    m_store.SetMemory(megabytes);
    UpdateControls();
}

void MainWindow::SetProcessors(std::uint32_t count) {
    m_store.SetProcessors(count);
    UpdateControls();
}

void MainWindow::SetCard(UINT command) {
    const std::size_t index = command - CmdCardFirst;
    if (command != CmdCardAuto && index >= m_cards.size()) return;
    m_store.SetCard(command == CmdCardAuto ? std::wstring() : m_cards[index].id);
    Refresh();
}

void MainWindow::ListUsb() {
    auto devices = Usb::Inventory();
    if (std::ranges::equal(devices, m_usb, {}, &Usb::Found::id, &Usb::Found::id)) return;
    m_usb = std::move(devices);
    RebuildMenus();
}

void MainWindow::GiveUsb(UINT command) {
    const std::size_t index = command - CmdUsbFirst;
    if (index >= m_usb.size()) return;
    const Usb::Found device = m_usb[index];
    const bool give = !std::ranges::contains(m_store.usb(), device.id);
    if (give && device.kind == Usb::Found::Kind::Whole &&
        !Confirm(m_hwnd, Text::Format(IDS_USB_HEADING, device.name), Text::Get(device.storage ? IDS_USB_STORAGE : IDS_USB_MESSAGE), Text::Get(IDS_USB_OK)))
        return;
    m_store.SetUsb(device.id, give);
}

void MainWindow::ShareFolder() {
    const auto picked = PickFolder(IDS_FOLDERS_TITLE);
    if (!picked) return;
    const std::wstring folder = picked->wstring();
    auto folders = m_store.folders();
    if (std::ranges::any_of(folders, [&](const Share::Wanted& shared) { return _wcsicmp(shared.path.c_str(), folder.c_str()) == 0; })) return;
    folders.push_back({folder});
    SaveFolders(std::move(folders), Text::Format(IDS_FOLDERS_SHARED, folder));
}

void MainWindow::OnFolder(UINT command) {
    const std::size_t what = (command - CmdFolderOpen) / kMostFolders, index = (command - CmdFolderOpen) % kMostFolders;
    auto folders = m_store.folders();
    if (index >= folders.size()) return;
    Share::Wanted& folder = folders[index];
    switch (static_cast<UINT>(CmdFolderOpen + what * kMostFolders)) {
    case CmdFolderOpen: ShellExecuteW(m_hwnd, L"open", folder.path.c_str(), nullptr, nullptr, SW_SHOWNORMAL); break;
    case CmdFolderReadOnly:
        folder.readOnly = !folder.readOnly;
        SaveFolders(std::move(folders), {});
        break;
    default: {
        const std::wstring told = Text::Format(IDS_FOLDERS_ENDED, folder.path);
        folders.erase(folders.begin() + static_cast<std::ptrdiff_t>(index));
        SaveFolders(std::move(folders), told);
        break;
    }
    }
}

void MainWindow::SaveFolders(std::vector<Share::Wanted> folders, const std::wstring& told) {
    m_store.SetFolders(std::move(folders));
    RebuildMenus();
    if (told.empty()) return;
    Log(Level::Info, told);
    SetStatus(Level::Info, told);
}

void MainWindow::SetLanguage(UINT command) {
    const std::size_t index = command - CmdLanguageFirst;
    if (command != CmdLanguageAuto && index >= m_languages.size()) return;
    if (Text::Use(command == CmdLanguageAuto ? std::wstring(L"auto") : m_languages[index].code, true)) ApplyLanguage();
}

// Everything that shows text is rebuilt; layout follows (labels change width, buttons stay equal).
void MainWindow::ApplyLanguage() {
    RebuildMenus();
    m_log.Relayout();
    m_apps.Relayout();
    for (const ButtonSpec& b : kButtons)
        if (b.text) SetWindowTextW(GetDlgItem(m_hwnd, static_cast<int>(b.id)), Text::Get(b.text).c_str());
    UpdateControls();
    StatusFromState();
    // Longer words may need a wider window (WM_GETMINMAXINFO).
    if (!IsZoomed(m_hwnd) && !IsIconic(m_hwnd)) {
        MINMAXINFO least{};
        SendMessageW(m_hwnd, WM_GETMINMAXINFO, 0, reinterpret_cast<LPARAM>(&least));
        RECT now{};
        GetWindowRect(m_hwnd, &now);
        if (now.right - now.left < least.ptMinTrackSize.x)
            SetWindowPos(m_hwnd, nullptr, 0, 0, least.ptMinTrackSize.x, now.bottom - now.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    Layout();
    RedrawWindow(m_hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
    m_access.ChildrenChanged();
    Refresh();  // the rows of "This PC" are texts too
}

// The palette may have changed (View > Theme, or Windows' app mode with "Follow Windows"): the
// title bar and backdrop, the menus (their background brush) and every surface are redone.
void MainWindow::ApplyTheme() {
    ApplyBackdrop(m_hwnd);
    RebuildMenus();
    Layout();
    RedrawWindow(m_hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME | RDW_ALLCHILDREN);
}

void MainWindow::ShowCommandLineHelp() {
    DialogSpec spec;
    spec.heading = Text::Get(IDS_CLI_HEADING);
    spec.message = Text::Get(IDS_CLI_MESSAGE);
    spec.monospace = Cli::HelpText();  // Copy takes this
    for (const Cli::HelpRow& row : Cli::HelpRows()) {
        using From = Cli::HelpRow::Kind;
        using To = HelpEntry::Kind;
        const To kind = row.kind == From::Title ? To::Title : row.kind == From::Heading ? To::Heading : row.kind == From::Command ? To::Term : To::Text;
        spec.help.push_back({kind, row.command, row.text});
    }
    spec.ok = Text::Get(IDS_CLOSE);
    spec.cancelButton = false;
    spec.extra = Text::Get(IDS_COPY);
    spec.width = 720;
    if (RunDialog(m_hwnd, spec).button == 2) CopyToClipboard(m_hwnd, spec.monospace);
}

// By a process of its own, which speaks English whatever language the window has.
void MainWindow::SaveReport() {
    m_reporting = true;
    SetStatus(Level::Info, Text::Get(IDS_REPORT_BUSY));
    m_reporter = std::jthread([hwnd = m_hwnd] {
        auto file = std::make_unique<Result<std::wstring>>();
        if (const auto child = StartSelf({L"report"})) {
            std::string said = ReadToEnd(*child);
            said.erase(std::min(said.find_first_of("\r\n"), said.size()));
            WaitForSingleObject(child->process.get(), INFINITE);
            DWORD code = 0;
            if (GetExitCodeProcess(child->process.get(), &code) && code == 0) *file = FromUtf8(said);
            else *file = Fail(FromUtf8(said));
        } else {
            *file = Fail(child.error());
        }
        PostOwned(hwnd, WM_APP_REPORTED, std::move(file));
    });
}

void MainWindow::OnReported(const Result<std::wstring>& file) {
    m_reporting = false;
    if (!file) {
        Log(Level::Error, file.error());
        return SetStatus(Level::Error, file.error());
    }
    Log(Level::Success, *file);
    StatusFromState();
    DialogSpec spec;
    spec.heading = Text::Get(IDS_REPORT_HEADING);
    spec.message = Text::Format(IDS_REPORT_MESSAGE, *file);
    spec.ok = Text::Get(IDS_CLOSE);
    spec.cancelButton = false;
    spec.extra = Text::Get(IDS_REPORT_SHOW);
    if (RunDialog(m_hwnd, spec).button != 2) return;
    const PIDLIST_ABSOLUTE item = ILCreateFromPathW(file->c_str());
    if (item) SHOpenFolderAndSelectItems(item, 0, nullptr, 0);
    ILFree(item);
}

void MainWindow::ShowAbout() {
    Inform(m_hwnd, Text::Get(IDS_ABOUT_HEADING), Text::Format(IDS_ABOUT_TEXT, Config::kAppTitle, Config::kAppVersion, Config::kCopyright));
}

}  // namespace WM::Ui
