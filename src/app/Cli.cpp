// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "app/Cli.h"
#include "app/Console.h"
#include "app/Help.h"
#include "app/Report.h"
#include "app/Shell.h"
#include "apps/MacApps.h"
#include "guest/Remote.h"
#include "gui/Dialogs.h"
#include "gui/MainWindow.h"
#include "image/AppleServers.h"
#include "image/InstallerPackage.h"
#include "image/RawDisk.h"
#include "setup/Disks.h"
#include "setup/Installer.h"
#include "setup/Removal.h"
#include "setup/Relocation.h"
#include "setup/Starter.h"
#include "setup/Update.h"
#include "support/Config.h"
#include "support/Handle.h"
#include "support/Journal.h"
#include "support/Settings.h"
#include "support/Text.h"
#include "usb/Inventory.h"
#include "vmm/Capabilities.h"
#include "vmm/Computer.h"
#include "vmm/Hcs.h"
#include "vmm/Machine.h"
#include "vmm/MachineProcess.h"
#include <Windows.h>
#include <shellapi.h>
#include <atomic>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <mutex>
#include <optional>
#include <span>
#include <stop_token>

namespace WM::Cli {
namespace {

constexpr DWORD kOrphanMs = 30'000;

Vmm::Requests g_requests;  // to the machine that runs here
bool g_unclean = false;    // the graphics library still has threads at work: nothing may run after the command

// Ctrl+C asks macOS to turn off, the second one cuts its power. A console that closes gives no time to ask.
BOOL WINAPI OnControl(DWORD event) {
    static std::atomic<bool> asked = false;
    SetEvent(event == CTRL_C_EVENT && !asked.exchange(true) ? g_requests.turnOff : g_requests.cut);
    return TRUE;
}

bool Ask(Vmm::Question question, std::stop_token over) {
    struct Words { UINT heading, message, yes; };
    static constexpr Words kWords[]{
        {IDS_CUT_HEADING, IDS_CUT_MESSAGE, IDS_BTN_CUT},
        {IDS_BREAK_HEADING, IDS_BREAK_MESSAGE, IDS_BTN_BREAK},
        {IDS_LOST_HEADING, IDS_LOST_MESSAGE, IDS_BTN_AGAIN},
        {IDS_STAYS, IDS_STAYS_TEXT, IDS_BTN_ANYWAY}};
    const Words& words = kWords[static_cast<int>(question)];
    MSG message;
    PeekMessageW(&message, nullptr, WM_USER, WM_USER, PM_NOREMOVE);  // this thread has a queue now, for the end of the question
    const std::stop_callback end(over, [thread = GetCurrentThreadId()] { PostThreadMessageW(thread, WM_QUIT, 0, 0); });
    const std::wstring heading = question == Vmm::Question::Stays ? Text::Format(words.heading, Settings::Read(Vmm::kStaysSetting)) : Text::Get(words.heading);
    return Ui::Confirm(nullptr, heading, Text::Get(words.message), Text::Get(words.yes), true);
}

std::optional<std::uint32_t> Parse(const std::wstring& text, std::uint32_t low, std::uint32_t high) {
    wchar_t* end = nullptr;
    const unsigned long value = std::wcstoul(text.c_str(), &end, 10);
    if (text.empty() || *end || value < low || value > high) return std::nullopt;
    return value;
}

std::wstring FullPath(const std::wstring& path) {
    std::error_code ignored;
    const auto full = std::filesystem::absolute(path, ignored);
    return ignored ? path : full.wstring();
}

int Usage(Console& console, std::wstring_view problem) {
    console.Status(Level::Error, problem);
    console.Err(L"WSmacOS.exe --help lists the commands.\n");
    return kUsage;
}

int Check(Console& console) {
    bool able = true;
    const Vmm::Examined examined = Vmm::Examine();
    for (const Vmm::Capability& item : examined.capabilities) {
        console.Status(item.level, std::format(L"{:<26} {}", item.name, item.detail));
        able = able && item.level != Level::Error;
    }
    for (const Gpu::Card& card : examined.cards)
        if (!card.usable()) console.Status(Level::Info, Text::Format(IDS_LOG_CARD_LACKS, card.name, card.lacks.front()));
    return able ? kOk : kUnavailable;
}

// For Gpu::Cards, which reads this in another process.
int DescribeCards(Console& console) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);  // a driver that fails has nothing to say to the person here
    const auto store = Vmm::Store::Load();
    Gpu::Choose(store.card());
    const auto cards = Gpu::DescribeCards(Vmm::GraphicsLibrary(store.folder()).wstring());
    console.Out(cards ? FromUtf8(*cards) : cards.error() + L"\n");
    return cards ? kOk : kFailed;
}

// "--inside": also those that cannot be pulled out, for tests.
int UsbDevices(Console& console, std::span<wchar_t*> arguments) {
    const bool inside = !arguments.empty() && arguments.front() == std::wstring_view(L"--inside");
    if (inside) arguments = arguments.subspan(1);
    auto store = Vmm::Store::Load();
    const auto devices = Usb::Inventory(inside);
    const auto given = [&](const Usb::Found& device) { return std::ranges::contains(store.usb(), device.id); };
    if (!arguments.empty()) {
        const auto number = Parse(arguments.front(), 1, static_cast<std::uint32_t>(devices.size()));
        if (!number) return Usage(console, L"usb needs a number of its list");
        store.SetUsb(devices[*number - 1].id, !given(devices[*number - 1]));
    }
    for (std::size_t i = 0; i < devices.size(); ++i) {
        static constexpr const wchar_t* kKinds[]{L"security key", L"serial port", L"device"};
        console.Line(
            std::format(
                L"{} {:2}  {}  ({:04X}:{:04X}, {})", given(devices[i]) ? L'*' : L' ', i + 1, devices[i].name, devices[i].vendor, devices[i].product,
                kKinds[static_cast<int>(devices[i].kind)]));
    }
    if (devices.empty()) console.Status(Level::Info, L"There is no USB device that macOS could have");
    return kOk;
}

// There is one machine at a time. The window turns it off through these events, and finds a running one by them.
// `name`: of the log that this run gets.
int OnMachine(Console& console, std::wstring_view name, const std::function<int(const Vmm::Requests& requests, const LogFn& log)>& work) {
    if (!IsElevated()) {
        console.Status(Level::Error, L"Virtual machines need administrator rights");
        return kUnavailable;
    }
    Vmm::Claim running;
    if (!running) {
        console.Status(Level::Error, Text::English(IDS_ERR_ALREADY));
        return kFailed;
    }
    const KernelHandle turnOff(CreateEventW(nullptr, FALSE, FALSE, Vmm::kTurnOffEvent)), cut(CreateEventW(nullptr, TRUE, FALSE, Vmm::kCutEvent)),
        picture(CreateEventW(nullptr, FALSE, FALSE, Vmm::kPictureEvent)), pace(CreateEventW(nullptr, FALSE, FALSE, Vmm::kPaceEvent)),
        paced(CreateEventW(nullptr, FALSE, FALSE, Vmm::kPacedEvent));
    if (!turnOff || !cut || !picture || !pace || !paced) {
        console.Status(Level::Error, ErrorText(L"CreateEvent", GetLastError()));
        return kFailed;
    }
    for (const auto* event : {&turnOff, &cut, &picture, &pace, &paced}) ResetEvent(event->get());  // from a run whose console is still open
    Settings::WriteDword(Vmm::kProcessSetting, GetCurrentProcessId());
    Journal::Open(name);
    for (const std::wstring& fact : Vmm::Facts()) Journal::Write(fact);
    g_requests = {turnOff.get(), cut.get(), picture.get(), pace.get(), paced.get()};
    SetConsoleCtrlHandler(nullptr, FALSE);  // a parent that ignores Ctrl+C hands that on to its children
    SetConsoleCtrlHandler(OnControl, TRUE);
    std::mutex lock;  // reports come from many threads
    const LogFn log = [&](std::wstring line) {
        const std::scoped_lock guard(lock);
        console.Status(Level::Info, line);
    };
    Hcs::EndOrphan(Settings::Read(Vmm::kMachineSetting), kOrphanMs, log);
    const int code = work(g_requests, log);
    Settings::Write(Vmm::kMachineSetting, {});
    Settings::WriteDword(Vmm::kProcessSetting, 0);
    SetConsoleCtrlHandler(OnControl, FALSE);
    running.Release();  // who waits for the end does not wait for the key that closes the console
    if (code == kOk) Journal::Close();
    return code;
}

// `prepare`: when it is certain that nothing else runs. `off`: what is left to do when macOS has turned off by itself.
int Run(
    Console& console, std::wstring_view name, const std::function<Result<Vmm::Settings>()>& prepare, const std::function<void(const LogFn& log)>& off = {}) {
    return OnMachine(console, name, [&](const Vmm::Requests& requests, const LogFn& log) -> int {
        auto prepared = prepare();
        if (!prepared) {
            console.Status(Level::Error, prepared.error());
            return kFailed;
        }
        Vmm::Settings& settings = *prepared;
        Journal::Write(
            std::format(
                L"machine: {} MB, {} processors, card {}, {}{} shared folders, clipboard {}, drive {}, camera {}, microphone {}, location {}, notifications {}, card readers {}, bluetooth {}",
                settings.memoryMb, settings.processors, settings.card.empty() ? L"automatic" : settings.card, settings.window ? L"" : L"no window, ",
                settings.shared.folders.size(), settings.shared.clipboard ? L"shared" : L"not shared", settings.shared.drive ? L"on" : L"off",
                settings.shared.camera ? L"on" : L"off", settings.shared.microphone ? L"on" : L"off", settings.shared.location ? L"on" : L"off",
                settings.shared.notices ? L"on" : L"off", settings.shared.cards ? L"on" : L"off", settings.shared.bluetooth ? L"on" : L"off"));
        Settings::WriteDword(Vmm::kMemoryGiven, settings.memoryMb);
        if (settings.wantedMb) console.Status(Level::Warning, Text::Format(IDS_LOG_LESS_MEMORY, settings.memoryMb / 1024, settings.wantedMb / 1024));
        settings.ask = Ask;
        settings.heard = [&](std::string_view line) { log(L"macOS: " + FromUtf8(line)); };
        settings.farewell = [](Guest::Commands::Farewell what, const std::wstring& program) {
            Settings::Write(Vmm::kStaysSetting, what == Guest::Commands::Farewell::Cancelled ? Vmm::kCancelled : program);
        };
        const auto outcome = Vmm::Run(settings, requests, log);
        if (!outcome) {
            console.Status(Level::Error, outcome.error());
            return kFailed;
        }
        static constexpr const wchar_t* kEnds[]{L"macOS turned off", L"the window was closed", L"its power was cut", L"the time is over"};
        console.Status(Level::Success, std::format(L"Ended: {}", kEnds[static_cast<int>(outcome->end)]));
        if (off && outcome->end == Vmm::Outcome::End::Guest && !outcome->again) off(log);
        console.Status(
            outcome->refused ? Level::Warning : Level::Info,
            std::format(
                L"Graphics interrupts: {} raised, {} delivered, {} refused; keys: {} sent, {} taken; sound: {} frames played, {} recorded", outcome->raised,
                outcome->delivered, outcome->refused, outcome->keysSent, outcome->keysTaken, outcome->framesPlayed, outcome->framesRecorded));
        if (!outcome->clean) {
            if (!outcome->lost) console.Status(Level::Warning, L"The graphics library did not finish in time");
            g_unclean = true;
        }
        if (outcome->again) Settings::Write(kAgainSetting, outcome->open);
        return outcome->again ? kAgain : kOk;
    });
}

// With the line ends of macOS, whatever the editor made of them.
std::optional<std::string> ReadScript(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::string text{std::istreambuf_iterator<char>(in), {}};
    std::erase(text, '\r');
    return in && !text.empty() ? std::optional(std::move(text)) : std::nullopt;
}

int RunMachine(Console& console, std::span<wchar_t*> arguments) {
    Vmm::Settings settings;
    settings.library = (std::filesystem::path(ModulePath()).parent_path() / Config::kGraphicsLibrary).wstring();
    settings.memoryMb = Vmm::DefaultMemoryMb();
    settings.processors = Vmm::DefaultProcessors();
    for (std::size_t i = 0; i < arguments.size(); ++i) {
        const std::wstring option = arguments[i];
        if (option == L"--no-window") { settings.window = false; continue; }
        if (option == L"--no-network") { settings.network = false; continue; }
        if (option == L"--no-clipboard") { settings.shared.clipboard = false; continue; }
        if (option == L"--no-camera") { settings.shared.camera = false; continue; }
        if (option == L"--no-microphone") { settings.shared.microphone = false; continue; }
        if (option == L"--no-location") { settings.shared.location = false; continue; }
        if (option == L"--no-notifications") { settings.shared.notices = false; continue; }
        if (option == L"--card-readers") { settings.shared.cards = true; continue; }
        if (option == L"--bluetooth") { settings.shared.bluetooth = true; continue; }
        if (i + 1 == arguments.size()) return Usage(console, std::format(L"{} is unknown or needs a value", option));
        const std::wstring value = arguments[++i];
        const auto number = [&](std::uint32_t& target, std::uint32_t low, std::uint32_t high) {
            const auto parsed = Parse(value, low, high);
            if (parsed) target = *parsed;
            return parsed.has_value();
        };
        bool valid = true;
        if (option == L"--disk") settings.disks.push_back(FullPath(value));
        else if (option == L"--memory") valid = number(settings.memoryMb, 2048, 1u << 20) && settings.memoryMb % 2 == 0;
        else if (option == L"--cpus") valid = number(settings.processors, 1, 64);
        else if (option == L"--time") valid = number(settings.seconds, 1, 1'000'000);
        else if (option == L"--size") {
            const std::size_t x = value.find(L'x');
            const auto width = Parse(value.substr(0, x), 640, 8192), height = x == value.npos ? std::nullopt : Parse(value.substr(x + 1), 480, 8192);
            valid = width && height;
            if (valid) {
                settings.width = static_cast<std::uint16_t>(*width);
                settings.height = static_cast<std::uint16_t>(*height);
            }
        }
        else if (option == L"--graphics") settings.library = FullPath(value);
        else if (option == L"--card") settings.card = value;
        else if (option == L"--frame") settings.frame = FullPath(value);
        else if (option == L"--state") settings.guestState = FullPath(value);
        else if (option == L"--serial") settings.serial = FullPath(value);
        else if (option == L"--share" || option == L"--share-read-only") settings.shared.folders.push_back({FullPath(value), option != L"--share"});
        else if (option == L"--script") {
            const auto script = ReadScript(value);
            valid = script.has_value();
            if (script) settings.script = *script;
        }
        else if (option == L"--type") {
            auto steps = Input::ParseScript(value);
            valid = steps.has_value();
            if (steps) settings.typing = std::move(*steps);
        }
        else return Usage(console, std::format(L"Unknown option {}", option));
        if (!valid) return Usage(console, std::format(L"{} does not take \"{}\"", option, value));
    }
    if (settings.disks.empty()) return Usage(console, L"run needs --disk");
    return Run(console, L"run", [&]() -> Result<Vmm::Settings> { return settings; });
}

// The first line of the standard input.
std::wstring ReadLine() {
    std::string line;
    char c = 0;
    for (DWORD read = 0; ReadFile(GetStdHandle(STD_INPUT_HANDLE), &c, 1, &read, nullptr) && read && c != '\n';) line += c;
    if (line.ends_with('\r')) line.pop_back();
    return FromUtf8(line);
}

// The options for the numbers of a Mac of the person, see Setup::Identity::Put.
bool IsNumber(std::wstring_view option) { return option == L"--serial" || option == L"--board" || option == L"--uuid" || option == L"--mac"; }

int Install(Console& console, std::span<wchar_t*> arguments) {
    const Vmm::Store store = Vmm::Store::Load();
    Setup::Wanted wanted;
    wanted.folder = store.folder();
    wanted.memoryMb = store.memoryForStart();
    wanted.processors = store.processors();
    wanted.card = store.card();
    wanted.ask = Ask;
    bool chosen = false;
    for (std::size_t i = 0; i < arguments.size(); ++i) {
        const std::wstring option = arguments[i];
        if (option == L"--window") { wanted.window = true; continue; }
        if (option == L"--keep-files") { wanted.keepFiles = true; continue; }
        if (option == L"--no-auto-login") { wanted.autoLogin = false; continue; }
        if (i + 1 == arguments.size()) return Usage(console, std::format(L"{} is unknown or needs a value", option));
        const std::wstring value = arguments[++i];
        std::optional<std::uint32_t> number;
        if (option == L"--folder") wanted.folder = FullPath(value);
        else if (option == L"--user") wanted.user = value;
        else if (option == L"--full-name") wanted.fullName = value;
        else if (IsNumber(option) && Setup::Identity().Put(option.substr(2), value)) wanted.numbers.emplace_back(option.substr(2), value);
        else if (option == L"--password") wanted.password = value == L"-" ? ReadLine() : value;
        else if (option == L"--disk-size" && (number = Parse(value, 64, 8192))) wanted.diskBytes = static_cast<std::uint64_t>(*number) << 30;
        else if (option == L"--memory" && (number = Parse(value, 4096, 1u << 20)) && *number % 2 == 0) {
            wanted.memoryMb = *number;
            chosen = true;
        } else if (option == L"--cpus" && (number = Parse(value, 1, 64))) wanted.processors = *number;
        else return Usage(console, std::format(L"{} does not take \"{}\"", option, value));
    }
    wanted.library = Vmm::GraphicsLibrary(wanted.folder);
    if (Vmm::Installed(wanted.folder)) {
        console.Status(Level::Error, Text::Format(IDS_SETUP_PRESENT, wanted.folder.wstring()));
        return kFailed;
    }
    const bool lines = console.Columns() == 0;  // for a window or a file: "[ 42%] text"
    return OnMachine(console, L"install", [&](const Vmm::Requests& requests, const LogFn& log) {
        if (!chosen && wanted.memoryMb < store.memoryMb()) log(Text::Format(IDS_LOG_LESS_MEMORY, wanted.memoryMb / 1024, store.memoryMb() / 1024));
        std::wstring last, stage;
        std::mutex lock;
        ULONGLONG spoke = 0;
        const auto done = Setup::Install(wanted, requests, [&](const Setup::Progress& progress) {
            const std::scoped_lock guard(lock);
            if (std::wstring name = Setup::NameOf(progress.stage); name != stage) Journal::Write(stage = std::move(name));
            if (!lines) return console.Progress(Setup::NameOf(progress.stage), progress.part, progress.detail);
            std::wstring line = std::format(L"[{:>3}%] {}", static_cast<int>(progress.part * 100), Setup::NameOf(progress.stage));
            if (!progress.detail.empty()) line += L"  \x00B7  " + progress.detail;
            // The first line of a stage at once, the others not more than twice a second.
            const ULONGLONG now = GetTickCount64();
            if (line == last || (now - spoke < 500 && line.substr(0, 20) == last.substr(0, 20))) return;
            console.Line(line);
            last = std::move(line);
            spoke = now;
        }, log);
        console.EndProgress();
        console.Status(done ? Level::Success : Level::Error, done ? Text::Get(IDS_SETUP_DONE) : done.error());
        return done ? kOk : kFailed;
    });
}

// The same command in a new process, whose card is not lost. It has the console from here on: this process would keep the
// memory of the old machine as long as it lives.
int Again() {
    std::wstring line = GetCommandLineW();
    if (const std::wstring open = Settings::Read(kAgainSetting); Guest::CanOpen(open)) line += L" --open \"" + open + L'"';  // the last one counts
    STARTUPINFOW startup{.cb = sizeof startup};
    PROCESS_INFORMATION child{};
    if (!CreateProcessW(ModulePath().c_str(), line.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &startup, &child)) return kFailed;
    const KernelHandle process(child.hProcess), thread(child.hThread);
    return kOk;
}

int Start(Console& console, std::span<wchar_t*> arguments, bool forWindow) {
    bool window = true, recovery = false;
    std::wstring open;
    for (std::size_t i = 0; i < arguments.size(); ++i) {
        const std::wstring_view option = arguments[i];
        if (option == L"--no-window") window = false;
        else if (option == L"--recovery") recovery = true;
        else if (option == L"--open" && i + 1 < arguments.size() && Guest::CanOpen(arguments[i + 1])) open = arguments[++i];
        else return Usage(console, std::format(L"start does not take \"{}\"", option));
    }
    const auto store = Vmm::Store::Load();
    const auto prepare = [&] {
        auto settings = Setup::Prepare(store, recovery);
        if (settings) settings->window = window;
        if (settings) settings->open = open;
        if (settings && Guest::IsIdentifier(open) && !settings->windowAgent.empty()) settings->window = false;  // that of the application is enough
        return settings;
    };
    // As long as the machine is this program's own, nobody starts it.
    const int code = Run(console, recovery ? L"recovery" : L"start", prepare, [&](const LogFn& log) {
        constexpr std::uint64_t kWorthSaying = 1ull << 30;
        const auto less = Setup::ShrinkSystemDisk(Vmm::Files(store.folder()).systemDisk);
        if (!less) log(less.error());
        else if (*less >= kWorthSaying) log(Text::Format(IDS_LOG_SHRUNK, FormatBytes(*less)));
    });
    return code == kAgain && !forWindow ? Again() : code;
}

// To another folder, while macOS is off.
// The progress of an errand: a bar, or a line for every percent where nobody could see one.
std::function<void(double)> Percents(Console& console, UINT name) {
    return [&console, text = Text::Get(name), last = -1](double part) mutable {
        if (console.Columns()) return console.Progress(text, part, {});
        if (const int percent = static_cast<int>(part * 100); std::exchange(last, percent) != percent) console.Line(std::format(L"[{:>3}%] {}", percent, text));
    };
}

int Move(Console& console, const std::filesystem::path& to) {
    auto store = Vmm::Store::Load();
    if (!store.installed()) {
        console.Status(Level::Error, Text::Format(IDS_REMOVE_NOTHING, store.folder().wstring()));
        return kFailed;
    }
    const KernelHandle errand(CreateEventW(nullptr, TRUE, FALSE, Vmm::kErrandEvent));
    return OnMachine(console, L"move", [&](const Vmm::Requests& requests, const LogFn& log) {
        Journal::Write(std::format(L"{} -> {}", store.folder().wstring(), to.wstring()));
        const auto done = Setup::Move(store, to, Percents(console, IDS_MOVE_DOING), requests);
        console.EndProgress();
        const bool there = store.folder() == to;
        if (there && !done) log(done.error());  // some of the old files are left
        console.Status(there ? Level::Success : Level::Error, there ? Text::Format(IDS_MOVE_DONE, to.wstring()) : done.error());
        return there ? kOk : kFailed;
    });
}

// `install`: loads the newer version and starts its Setup, which replaces this program.
int Update(Console& console, bool install) {
    if (!install) {
        const auto version = Setup::Update::Ask({});
        if (!version) {
            console.Status(Level::Error, version.error());
            return kFailed;
        }
        console.Status(Level::Success, version->empty() ? Text::Get(IDS_UPDATE_NONE) : Text::Format(IDS_UPDATE_FOUND, *version));
        return kOk;
    }
    const KernelHandle errand(CreateEventW(nullptr, TRUE, FALSE, Vmm::kErrandEvent));
    return OnMachine(console, L"update", [&](const Vmm::Requests& requests, const LogFn& log) {
        std::stop_source stop;
        const KernelHandle over(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        std::jthread asked([&] {
            const HANDLE events[] = {over.get(), requests.turnOff, requests.cut};
            if (WaitForMultipleObjects(static_cast<DWORD>(std::size(events)), events, FALSE, INFINITE) != WAIT_OBJECT_0) stop.request_stop();
        });
        const ScopeExit end([&] { SetEvent(over.get()); });
        const auto percents = Percents(console, IDS_UPDATE_DOING);
        const auto started = Setup::Update::Install(
            [&](std::uint64_t done, std::uint64_t total) { percents(total ? static_cast<double>(done) / static_cast<double>(total) : 0); }, log,
            stop.get_token());
        console.EndProgress();
        console.Status(started ? Level::Success : Level::Error, started ? Text::Get(IDS_UPDATE_STARTED) : started.error());
        return started ? kOk : kFailed;
    });
}

// Without a size: what there is.
int Disk(Console& console, std::span<wchar_t*> arguments) {
    const auto store = Vmm::Store::Load();
    const auto disk = Vmm::Files(store.folder()).systemDisk;
    if (!store.installed()) {
        console.Status(Level::Error, Text::Format(IDS_REMOVE_NOTHING, store.folder().wstring()));
        return kFailed;
    }
    const Vmm::Claim running;
    if (!running) {
        console.Status(Level::Error, Text::Get(IDS_REMOVE_RUNNING));
        return kFailed;
    }
    const std::uint64_t most = Setup::MostOf(disk) >> 30;
    if (arguments.empty()) {
        console.Line(std::format(L"{}: {}, at most {} GB", disk.wstring(), FormatBytes(std::filesystem::file_size(disk)), most));
        return kOk;
    }
    const auto wanted = Parse(arguments.front(), 1, 65536);
    if (!wanted || arguments.size() > 1) return Usage(console, L"disk takes a number of GB");
    if (*wanted <= most) return Usage(console, std::format(L"the disk of macOS has {} GB already, and it can only grow", most));
    const auto grown = Setup::GrowSystemDisk(disk, static_cast<std::uint64_t>(*wanted) << 30);
    console.Status(grown ? Level::Success : Level::Error, grown ? Text::Format(IDS_LOG_GROWN, FormatGigabytes(*wanted)) : grown.error());
    return grown ? kOk : kFailed;
}

// The numbers that make this Mac different from all others. Only those that the person gives are changed.
int ShowIdentity(Console& console, std::span<wchar_t*> arguments) {
    const auto file = Vmm::Files(Vmm::Store::Load().folder()).identity;
    const auto show = [&](const Setup::Identity& mac) {
        for (const auto& [name, value] : {std::pair{L"serial", &mac.serial}, {L"board", &mac.board}, {L"uuid", &mac.uuid}, {L"mac", &mac.mac}})
            console.Line(std::format(L"  --{} {}", name, *value));
    };
    if (!std::filesystem::exists(file)) {
        console.Status(Level::Error, Text::Format(IDS_REMOVE_NOTHING, file.parent_path().wstring()));
        return kFailed;
    }
    std::optional<Vmm::Claim> running;
    if (!arguments.empty() && !running.emplace()) {
        console.Status(Level::Error, Text::Get(IDS_REMOVE_RUNNING));
        return kFailed;
    }
    auto before = Setup::Identity::Of(file);
    if (!before) {
        console.Status(Level::Error, before.error());
        return kFailed;
    }
    if (arguments.empty()) {
        show(*before);
        return kOk;
    }

    Setup::Identity mac = *before;
    for (std::size_t i = 0; i < arguments.size(); i += 2) {
        const std::wstring option = arguments[i];
        if (!IsNumber(option) || i + 1 == arguments.size()) return Usage(console, std::format(L"{} is unknown or needs a value", option));
        if (!mac.Put(option.substr(2), arguments[i + 1]))
            return Usage(console, std::format(L"no Mac has this {}: \"{}\". Nothing was changed", option, arguments[i + 1]));
    }
    if (auto saved = mac.Save(file); !saved) {
        console.Status(Level::Error, saved.error());
        return kFailed;
    }
    console.Line(L"Before, to go back:");
    show(*before);
    console.Line(L"From the next start on:");
    show(mac);
    return kOk;
}

int ListApps(Console& console) {
    const auto machine = Vmm::Store::Load().folder();
    auto apps = Apps::Ask(machine);
    if (!apps) {  // what macOS told before is worth something too
        console.Status(Level::Warning, apps.error());
        apps = Apps::Known(machine);
        if (apps->empty()) return kFailed;
    }
    for (const Apps::App& app : *apps) console.Line(std::format(L"{} {:<44} {:<12} {}", app.apple ? L" " : L"*", app.id, app.version, app.name));
    return kOk;
}

// A shortcut has no console, or one that goes away with this program: the person reads it in a window.
int Failed(Console& console, const std::wstring& why) {
    if (console.heard()) console.Status(Level::Error, why);
    else Ui::Inform(nullptr, Config::kAppTitle, why);
    return kFailed;
}

// By its identifier even without administrator rights; by its name if the list is known.
int OpenApp(Console& console, std::span<wchar_t*> arguments) {
    const bool start = arguments.size() == 2 && std::wstring_view(arguments[0]) == L"--start",
               apart = arguments.size() == 2 && std::wstring_view(arguments[0]) == L"--apart";
    if (arguments.size() != (start || apart ? 2u : 1u)) return Usage(console, L"open-app needs one application");
    std::wstring what = arguments.back();
    if (start) Text::UseSaved();
    if (!Guest::CanOpen(what)) {
        const auto machine = Vmm::Store::Load().folder();
        auto apps = Apps::Known(machine);
        if (!Apps::Find(apps, what))
            if (auto now = Apps::Ask(machine)) apps = std::move(*now);
        const Apps::App* app = Apps::Find(apps, what);
        if (!app) return Failed(console, Text::Format(IDS_ERR_APP_UNKNOWN, what));
        what = app->id;
    }
    if (start && !Guest::MachineListens()) {
        if (Ui::MainWindow::TellOpenWindow(Ui::MainWindow::Tell::Open, {what})) return kOk;
        // A window of ours starts macOS and shows only its icon in the notification area, see main.cpp.
        const std::wstring program = ModulePath(), rest = L"open-app --window " + what;
        SHELLEXECUTEINFOW info{sizeof info};
        info.fMask = SEE_MASK_NOASYNC;
        info.lpVerb = IsElevated() || !CanElevate() ? L"open" : L"runas";
        info.lpFile = program.c_str();
        info.lpParameters = rest.c_str();
        info.nShow = SW_SHOWNORMAL;
        if (ShellExecuteExW(&info) || GetLastError() == ERROR_CANCELLED) return kOk;
        return Failed(console, ErrorText(Text::Get(IDS_ERR_ELEVATE), GetLastError()));
    }
    const auto done = apart || start ? Apps::OpenApart(what) : Apps::Open(what);
    return done ? kOk : Failed(console, done.error());
}

int RemoveApp(Console& console, const std::wstring& what) {
    const auto apps = Apps::Ask(Vmm::Store::Load().folder());
    const Apps::App* app = apps ? Apps::Find(*apps, what) : nullptr;
    const auto done = !apps ? Fail(apps.error()) : !app ? Fail(Text::Format(IDS_ERR_APP_UNKNOWN, what)) : Apps::MoveToTrash(*app);
    if (!done) console.Status(Level::Error, done.error());
    return done ? kOk : kFailed;
}

int InstallApps(Console& console, std::span<wchar_t*> arguments) {
    const bool trust = !arguments.empty() && std::wstring_view(arguments[0]) == L"--trust";
    if (trust) arguments = arguments.subspan(1);
    if (arguments.empty()) return Usage(console, L"install-app needs a file");
    int code = kOk;
    for (const wchar_t* argument : arguments) {
        const std::filesystem::path file = FullPath(argument);
        bool refused = false;
        const auto done = Apps::Install(file, {.progress = [&](Apps::Step step, double part) {
            static constexpr const wchar_t* kSteps[]{L"Sending", L"Checking", L"Installing"};
            console.Progress(kSteps[static_cast<int>(step)], std::max(part, 0.0), file.filename().wstring());
        }, .trust = [&](const std::wstring& signer) {
            console.EndProgress();
            console.Status(
                Level::Warning,
                std::format(L"macOS does not trust {}: {}", file.filename().wstring(), signer.empty() ? L"nobody has signed it" : L"signed by " + signer));
            refused = !trust;
            return trust;
        }});
        console.EndProgress();
        if (refused) console.Status(Level::Error, L"Not installed. \"install-app --trust <file>\" installs it all the same");
        else if (!done) console.Status(Level::Error, done.error());
        else if (done->opened) console.Status(Level::Info, std::format(L"{} is open in macOS, go on there", file.filename().wstring()));
        else if (done->names.empty()) console.Status(Level::Success, std::format(L"{} is installed", file.filename().wstring()));
        else for (const std::wstring& name : done->names) console.Status(Level::Success, std::format(L"{} is installed", name));
        if (refused || !done) code = kFailed;
    }
    return code;
}

int WriteMedia(Console& console, const std::wstring& package, const std::wstring& disk) {
    const auto opened = Image::InstallerPackage::Open(package);
    auto tar = opened ? opened->ApplicationTar([&](std::uint64_t done, std::uint64_t total) {
        console.Progress(L"Unpacking", static_cast<double>(done) / static_cast<double>(total), FormatBytes(done));
    }) : Fail(opened.error());
    if (tar) Image::FinishTar(*tar);
    const auto written = tar ? Image::WriteRawDisk(disk, *tar) : Fail(tar.error());
    console.EndProgress();
    if (!written) {
        console.Status(Level::Error, written.error());
        return kFailed;
    }
    console.Status(
        Level::Success,
        std::format(L"{} written; the application also needs the package itself, {} bytes, as SharedSupport.dmg", FormatBytes(tar->size()), opened->size()));
    return kOk;
}

int DownloadSystem(Console& console, const std::filesystem::path& folder) {
    std::stop_source stop;  // Ctrl+C ends the program; the files go on from there the next time
    const auto load = [&](Result<Image::Source> source, const wchar_t* name) -> Result<> {
        if (!source) return Fail(source.error());
        if (!source->version.empty())
            console.Status(Level::Info, std::format(L"macOS {} ({}), {}", source->version, source->build, FormatBytes(source->bytes)));
        return Image::Load(*source, folder / name, [&](std::uint64_t done, std::uint64_t total) {
            console.Progress(name, static_cast<double>(done) / static_cast<double>(std::max<std::uint64_t>(total, 1)), FormatBytes(done));
        }, [&](std::wstring line) { console.Status(Level::Info, line); }, stop.get_token());
    };
    auto done = load(Image::FindRecovery(stop.get_token()), Config::kRecoveryImage);
    if (done) done = load(Image::FindInstaller(Config::kSystemVersion, stop.get_token()), Config::kInstallerPackage);
    console.EndProgress();
    if (!done) console.Status(Level::Error, done.error());
    return done ? kOk : kFailed;
}

int Report(Console& console, const std::filesystem::path& place) {
    const auto written = WriteReport(place);
    if (written) console.Line(written->wstring());
    else console.Status(Level::Error, written.error());
    return written ? kOk : kFailed;
}

int Uninstall(Console& console, bool sure) {
    const std::filesystem::path folder = Vmm::Store::Load().folder();
    const std::uint64_t bytes = Setup::Removable(folder);
    if (!bytes) return Failed(console, Text::Format(IDS_REMOVE_NOTHING, folder.wstring()));
    if (!sure) {
        console.Status(
            Level::Warning,
            std::format(
                L"macOS in {} with everything in it, {}, would be deleted for good. Say \"uninstall --yes\" for that", folder.wstring(), FormatBytes(bytes)));
        return kUsage;
    }
    if (const auto removed = Setup::Remove(folder); !removed) return Failed(console, removed.error());
    console.Status(Level::Success, Text::Format(IDS_LOG_REMOVED, FormatBytes(bytes)));
    return kOk;
}

int CheckLanguages(Console& console, const std::wstring& file) {
    const std::vector<Text::Report> reports = Text::Check(file);
    if (reports.empty() && !file.empty()) {
        console.Status(Level::Error, std::format(L"{} is not a language file", file));
        return kFailed;
    }
    bool good = true;
    for (const Text::Report& report : reports) {
        const bool whole = report.missing.empty() && report.unknown.empty() && report.placeholders.empty();
        good = good && whole;
        console.Status(whole ? Level::Success : Level::Warning,
                       std::format(L"{} ({}): {}%, missing {}, unknown {}, broken placeholders {}", report.language.name, report.file,
                                   report.language.Coverage(), report.missing.size(), report.unknown.size(), report.placeholders.size()));
        for (const UINT id : report.missing) console.Line(std::format(L"       missing {} {}", id, Text::English(id)));
    }
    return good ? kOk : kFailed;
}

int Dispatch(int argc, wchar_t** argv) {
    const bool shortcut = argc > 2 && argv[1] == std::wstring_view(L"open-app") && argv[2] == std::wstring_view(L"--start");
    Console console(!shortcut);
    std::span arguments(argv + 1, static_cast<std::size_t>(argc - 1));
    const bool forWindow = !arguments.empty() && arguments[0] == std::wstring_view(kForWindow);
    if (forWindow) {
        Text::UseSaved();
        arguments = arguments.subspan(1);
    }
    const std::wstring command = arguments.empty() ? L"--help" : arguments[0];
    if (command == L"--help" || command == L"help" || command == L"-h" || command == L"/?") {
        const int columns = console.Columns();  // none for a file or a pipe
        console.Out(HelpText(columns > 0 ? columns : 100, console.color()));
        return kOk;
    }
    if (command == L"--version") {
        console.Line(std::format(L"{} {}", Config::kAppTitle, Config::kAppVersion));
        return kOk;
    }
    if (command == L"check") return Check(console);
    if (command == L"cards") return DescribeCards(console);
    if (command == L"usb") return UsbDevices(console, arguments.subspan(1));
    if (command == L"install") return Install(console, arguments.subspan(1));
    if (command == L"uninstall") {
        const bool sure = arguments.size() == 2 && std::wstring_view(arguments[1]) == L"--yes";
        return arguments.size() > (sure ? 2u : 1u) ? Usage(console, L"uninstall takes only --yes") : Uninstall(console, sure);
    }
    if (command == L"move") return arguments.size() == 2 ? Move(console, FullPath(arguments[1])) : Usage(console, L"move needs a folder");
    if (command == L"disk") return Disk(console, arguments.subspan(1));
    if (command == L"identity") return ShowIdentity(console, arguments.subspan(1));
    if (command == L"update") {
        const bool install = arguments.size() == 2 && std::wstring_view(arguments[1]) == L"--yes";
        return arguments.size() > (install ? 2u : 1u) ? Usage(console, L"update takes only --yes") : Update(console, install);
    }
    if (command == L"start") return Start(console, arguments.subspan(1), forWindow);
    if (command == L"run") return RunMachine(console, arguments.subspan(1));
    if (command == L"picture" || command == L"stop") {
        const bool now = arguments.size() == 2 && std::wstring_view(arguments[1]) == L"--now";
        if (arguments.size() > (now ? 2u : 1u) || (now && command == L"picture"))
            return Usage(console, std::format(L"{} does not take \"{}\"", command, arguments[1]));
        const KernelHandle running(OpenMutexW(SYNCHRONIZE, FALSE, Vmm::kRunning));
        const KernelHandle event(OpenEventW(EVENT_MODIFY_STATE, FALSE, command == L"picture" ? Vmm::kPictureEvent : now ? Vmm::kCutEvent : Vmm::kTurnOffEvent));
        if (running && !event && GetLastError() == ERROR_ACCESS_DENIED) {
            console.Status(Level::Error, L"Virtual machines need administrator rights");
            return kUnavailable;
        }
        if (!running || !event) return Failed(console, Text::English(IDS_NOT_RUNNING));
        if (command == L"picture") return SetEvent(event.get()) ? kOk : Failed(console, ErrorText(command, GetLastError()));
        if (!now) console.Status(Level::Info, L"macOS is asked to turn off. Programs with unsaved work ask first");
        if (const auto off = Vmm::TurnOff(now); !off) return Failed(console, off.error());
        console.Status(Level::Success, L"macOS is off");
        return kOk;
    }
    if (command == L"type") {
        if (arguments.size() != 2 || !Input::ParseScript(arguments[1])) return Usage(console, L"type needs a script, for example \"0:hello|\"");
        if (const auto typed = Input::TypeOnMachine(arguments[1]); !typed) {
            console.Status(Level::Error, typed.error());
            return kFailed;
        }
        return kOk;
    }
    if (command == L"shell") {
        const bool root = arguments.size() > 1 && std::wstring_view(arguments[1]) == L"--root";
        std::wstring line;
        for (const wchar_t* word : arguments.subspan(root ? 2 : 1)) line += (line.empty() ? L"" : L" ") + std::wstring(word);
        const auto ended = RunShell(std::move(line), root);
        if (!ended) console.Status(Level::Error, ended.error());
        return ended ? *ended : kFailed;
    }
    if (command == L"apps") return arguments.size() == 1 ? ListApps(console) : Usage(console, L"apps takes nothing");
    if (command == L"open-app") return OpenApp(console, arguments.subspan(1));
    if (command == L"remove-app") return arguments.size() == 2 ? RemoveApp(console, arguments[1]) : Usage(console, L"remove-app needs one application");
    if (command == L"install-app") return InstallApps(console, arguments.subspan(1));
    if (command == L"media")
        return arguments.size() == 3 ? WriteMedia(console, arguments[1], arguments[2]) : Usage(console, L"media needs a package and a disk file");
    if (command == L"download") return arguments.size() == 2 ? DownloadSystem(console, FullPath(arguments[1])) : Usage(console, L"download needs a folder");
    if (command == L"report")
        return arguments.size() < 3 ? Report(console, arguments.size() == 2 ? FullPath(arguments[1]) : ReportFolder().wstring())
                                    : Usage(console, L"report takes one folder or file");
    if (command == L"lng-check") return CheckLanguages(console, arguments.size() > 1 ? arguments[1] : L"");
    if (command == L"lng-export") {
        if (arguments.size() != 2) return Usage(console, L"lng-export needs a file name");
        if (Text::ExportTemplate(arguments[1])) return kOk;
        console.Status(Level::Error, ErrorText(arguments[1], GetLastError()));
        return kFailed;
    }
    return Usage(console, std::format(L"Unknown command {}", command));
}

}  // namespace

int Run(int argc, wchar_t** argv) {
    const int code = Dispatch(argc, argv);  // the console is free again
    if (g_unclean) TerminateProcess(GetCurrentProcess(), static_cast<UINT>(code));  // no farewell to a driver that may hang
    return code;
}

}  // namespace WM::Cli
