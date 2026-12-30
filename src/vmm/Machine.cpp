// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "vmm/Machine.h"
#include "vmm/Picture.h"
#include "audio/SoundDevice.h"
#include "bridges/Clipboard.h"
#include "bridges/Drive.h"
#include "bridges/Location.h"
#include "bridges/Notices.h"
#include "gpu/Cards.h"
#include "gpu/GraphicsDevice.h"
#include "guest/Commands.h"
#include "input/InputDevice.h"
#include "support/Config.h"
#include "support/Handle.h"
#include "support/Journal.h"
#include "support/Settings.h"
#include "support/Text.h"
#include "usb/Bluetooth.h"
#include "usb/Controller.h"
#include "usb/Lender.h"
#include "usb/SmartCards.h"
#include "usb/Webcam.h"
#include "vmm/ChannelWatch.h"
#include "vmm/Computer.h"
#include "vmm/Curtain.h"
#include "vmm/DiskActivity.h"
#include "vmm/Hcs.h"
#include "vmm/HostSleep.h"
#include "vmm/MachineProcess.h"
#include "vmm/Network.h"
#include "vmm/Panic.h"
#include "vmm/SerialLog.h"
#include "windows/WindowDesk.h"
#include <objbase.h>
#include <algorithm>
#include <atomic>
#include <format>
#include <iterator>
#include <memory>
#include <optional>
#include <ranges>
#include <thread>

#pragma comment(lib, "ole32.lib")

namespace WM::Vmm {
namespace {

using Json::Object;
using Json::Value;

constexpr ULONGLONG kShortRunMs = 60'000;
constexpr std::uint32_t kShortRuns = 5;
constexpr std::uint32_t kRefusedStarts = 6;  // in a row, each with other numbers for its channels
constexpr ULONGLONG kStartMs = 20'000;  // a kernel that cannot start has restarted by then
// The processors of a machine are threads of Windows. Without the assistance of the scheduler they get the lowest priority of
// all, 1, as soon as they compute, and one busy program of Windows for each processor stops macOS altogether, even its
// start. Programs have 8: at the same level each of the many steps between macOS and its devices would wait for its turn.
constexpr std::uint32_t kProcessorPriority = 9;
constexpr DWORD kCloseMs = 3'000;  // for the windows of single programs, whose card is lost; usual are 100
constexpr ULONGLONG kFirmMs = 60'000;  // for macOS to turn off when no program may keep it on, or without a graphics card; usual are 30
constexpr ULONGLONG kPatienceMs = 180'000;  // with an uncertain start that says nothing and reads nothing; usual are 10 seconds until the first word

Value Number(std::uint64_t n) { return Value(n); }

std::wstring GuidText(const GUID& guid) {
    wchar_t text[40]{};
    StringFromGUID2(guid, text, static_cast<int>(std::size(text)));
    return std::wstring(text + 1, 36);  // without the braces
}

struct Multithreaded {
    const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    Multithreaded() = default;
    Multithreaded(const Multithreaded&) = delete;
    Multithreaded& operator=(const Multithreaded&) = delete;
    ~Multithreaded() { if (SUCCEEDED(hr)) CoUninitialize(); }
};

// The HDV host lives in this process; its teardown waits for the callbacks that are still running.
struct DeviceHost {
    HDV_HOST handle = nullptr;
    DeviceHost() = default;
    DeviceHost(const DeviceHost&) = delete;
    DeviceHost& operator=(const DeviceHost&) = delete;
    ~DeviceHost() { Close(); }
    void Close() noexcept { if (handle) HdvTeardownDeviceHost(std::exchange(handle, nullptr)); }
};

// Not so for a program that a service or another computer has started.
bool HasDesktop() {
    USEROBJECTFLAGS flags{};
    return GetUserObjectInformationW(GetProcessWindowStation(), UOI_FLAGS, &flags, sizeof flags, nullptr) && (flags.dwFlags & WSF_VISIBLE);
}

// What the library tells of its windows, on their thread. It may tell until the process ends.
struct WindowNews {
    KernelHandle lost{CreateEventW(nullptr, FALSE, FALSE, nullptr)};  // the graphics card
    KernelHandle leaving{CreateEventW(nullptr, FALSE, FALSE, nullptr)};  // Windows restarts, shuts down or signs out
};

const WindowNews& Listen(const Gpu::Library& library, bool installing) {
    static const WindowNews news;
    // What stands behind the title of the window. The library copies all of them.
    const auto part = [](UINT text) { return L" - " + Text::Get(text); };
    const std::wstring full = L" - Alt+Enter: " + Text::Get(IDS_MI_FULL_SCREEN);
    const std::string holds = ToUtf8(Text::Get(installing ? IDS_HOLDS_INSTALLING : IDS_HOLDS));
    const std::string lost = ToUtf8(part(IDS_TITLE_LOST));
    const std::string keyboard = ToUtf8(full + part(IDS_TITLE_KEYBOARD));
    const std::string pointer = ToUtf8(part(IDS_TITLE_POINTER));
    const std::string both = ToUtf8(full + part(IDS_TITLE_BOTH));
    const RvgWindowWords words{holds.c_str(), lost.c_str(), keyboard.c_str(), pointer.c_str(), both.c_str()};
    library.speak(&words, [](void*, std::uint32_t what) { SetEvent(what == RVG_WINDOW_NEWS_GPU_LOST ? news.lost.get() : news.leaving.get()); }, nullptr);
    return news;
}

// One question at a time; `yes` is set when the person agrees.
class Asking {
public:
    explicit Asking(const decltype(Settings::ask)& ask) : m_ask(ask) {}
    void Ask(Question question, HANDLE yes) {
        if (!m_ask) {
            SetEvent(yes);
            return;
        }
        if (m_open.exchange(true)) return;
        m_thread = std::jthread([this, question, yes](std::stop_token over) {
            const bool agreed = m_ask(question, over);
            m_open = false;
            if (agreed) SetEvent(yes);
        });
    }

private:
    const decltype(Settings::ask)& m_ask;
    std::atomic<bool> m_open = false;
    std::jthread m_thread;  // last: it ends before the rest goes
};

}  // namespace

// What Windows is asked for, the best first; versions of Windows differ in what they take together.
// `ranked`: the processors get kProcessorPriority. Without it Windows gives them priority 1 as soon as they compute, and
// programs of Windows that are busy keep one of them from running for minutes, maybe the one that holds a lock of macOS.
// Memory page by page, as our devices ask for it, takes 3 s per GB on some processors, but it also works while other
// programs hold most of it. In one go is faster, pinned is nearly as fast.
struct Way {
    enum class Memory { AtOnce, Pinned, Paged };
    bool ranked;
    Memory memory;
};
constexpr Way kWays[]{{true, Way::Memory::AtOnce},  // refused by 26300, taken by 28000
                      {true, Way::Memory::Pinned},
                      {true, Way::Memory::Paged},
                      {false, Way::Memory::AtOnce},
                      {false, Way::Memory::Paged}};

// The first way from `way` on that such a machine may be tried in. Only so much memory can be held in place, and every
// program needs a little of it for each read and write. Memory in one go takes its size of that, for our devices see all
// of it; pinned memory counts twice, once for the machine and once for the devices. With 14 of 32 GB pinned, consoles and
// network services failed all over Windows, with 16 no program got a graphics card. The pictures of macOS on a card without
// memory of its own (`own`, in MB) are held in place too: up to 5.5 GB have been measured, with a film on the display of the single
// windows. Where they find no room, the driver loses the card, and with it every picture until macOS starts again.
std::size_t NextWay(std::size_t way, std::uint32_t megabytes, std::uint64_t own) {
    constexpr std::uint64_t kOwnMb = 3072, kPicturesMb = 6144;
    const std::uint64_t spared = 2048 + (own < kOwnMb ? kPicturesMb : 0);
    std::uint64_t lockable = LockableMb();
    if (!lockable) {
        MEMORYSTATUSEX memory{sizeof memory};
        GlobalMemoryStatusEx(&memory);
        lockable = memory.ullTotalPhys / 10 * 9 >> 20;
    }
    const auto fits = [&](Way::Memory kind) {
        return kind == Way::Memory::Paged || (kind == Way::Memory::Pinned ? 2ull : 1ull) * megabytes + spared <= lockable;
    };
    while (way < std::size(kWays) && !fits(kWays[way].memory)) ++way;
    return way;
}

static Value Configuration(const Settings& settings, const Network& network, const SerialLog& serial, const Way& way) {
    Object disks;
    for (std::size_t i = 0; i < settings.disks.size(); ++i)
        disks[std::to_wstring(i)] = Object{{L"Type", L"VirtualDisk"}, {L"Path", settings.disks[i]}};

    // Our devices are found by their identity, so throwaway objects name them here.
    const Input::InputDevice input;
    const Gpu::GraphicsDevice graphics{Gpu::Library{}};
    const Audio::SoundDevice sound(Audio::Direction::Plays), microphone(Audio::Direction::Records);
    const Guest::AgentDevice agent;
    const Guest::SocketDevice sockets;
    const Share::FolderDevice folders;
    const Usb::Controller usb;
    const std::vector<const Pci::Device*> present{&graphics, &input, &sound, &agent, &sockets, &folders, &usb, &microphone};
    Object devices;
    for (const Pci::Device* device : present)
        devices[GuidText(device->identity().instance)] =
            Object{{L"EmulatorId", GuidText(device->identity().emulator)}, {L"HostingModel", L"External"}};

    Object adapters;
    if (!network.endpoint().empty())
        adapters[L"primary"] = Object{{L"EndpointId", network.endpoint()}, {L"MacAddress", network.mac()}};
    Object ports;
    if (!serial.pipe().empty()) ports[L"0"] = Object{{L"NamedPipe", serial.pipe()}};
    Object processor{{L"Count", Number(settings.processors)}};
    if (way.ranked) {
        processor[L"EnableSchedulerAssist"] = true;
        processor[L"DefaultVpCpuPriority"] = Number(kProcessorPriority);
    }
    Object memory{{L"SizeInMB", Number(settings.memoryMb)},
                  {L"AllowOvercommit", way.memory != Way::Memory::AtOnce},
                  // Room for the 1 GiB region below 4 GiB, where macOS places the BARs.
                  {L"LowMmioGapInMB", Number(Pci::GuestMemory::kGapMb)},
                  {L"HighMmioBaseInMB", Number(65536)},
                  {L"HighMmioGapInMB", Number(8192)}};
    if (way.memory == Way::Memory::Pinned) {
        memory[L"PinBackingPages"] = true;
        memory[L"BackingPageSize"] = L"Large";
    }
    Object machine{
        {L"StopOnReset", true},
        // macOS reads the clock as UTC; with local time it starts with the wrong hour and jumps once the network corrects it.
        {L"Chipset",
         Object{
             {L"UseUtc", true},
             {L"Uefi", Object{{L"BootThis", Object{{L"DeviceType", L"ScsiDrive"}, {L"DevicePath", L"primary"}, {L"DiskNumber", Number(0)}}}}}}},
        {L"ComputeTopology", Object{{L"Memory", memory}, {L"Processor", processor}}},
        {L"Devices", Object{
                         {L"NetworkAdapters", adapters},
                         {L"Scsi", Object{{L"primary", Object{{L"Attachments", disks}}}}},
                         {L"Keyboard", Object{}},
                         {L"Mouse", Object{}},
                         {L"ComPorts", ports},
                         {L"FlexibleIov", devices}}}};
    if (!settings.guestState.empty()) machine[L"GuestState"] = Object{{L"GuestStateFilePath", settings.guestState}};
    return Object{
        {L"Owner", Config::kAppTitle},
        {L"SchemaVersion", Object{{L"Major", Number(2)}, {L"Minor", Number(5)}}},
        {L"ShouldTerminateOnLastHandleClosed", true},
        {L"VirtualMachine", machine}};
}

Result<Outcome> Run(Settings settings, const Requests& requests, const LogFn& log) {
    const auto say = [&](std::wstring text) { if (log) log(std::move(text)); };
    const Multithreaded apartment;
    Gpu::Choose(settings.card);
    const auto library = Gpu::Library::Load(settings.library);
    if (!library) return Fail(library.error());
    const WindowNews& news = Listen(*library, settings.installing);
    Journal::Survive(news.lost.get());

    if (!settings.guestState.empty() && GetFileAttributesW(settings.guestState.c_str()) == INVALID_FILE_ATTRIBUTES)
        if (const HRESULT hr = HcsCreateEmptyGuestStateFile(settings.guestState.c_str()); FAILED(hr))
            return Fail(ErrorText(settings.guestState, static_cast<unsigned long>(hr)));

    const KernelHandle exited(CreateEventW(nullptr, TRUE, FALSE, nullptr)), closed(CreateEventW(nullptr, FALSE, FALSE, nullptr)),
        given_up(CreateEventW(nullptr, TRUE, FALSE, nullptr)), farewell(CreateEventW(nullptr, FALSE, FALSE, nullptr)),
        stays(CreateEventW(nullptr, FALSE, FALSE, nullptr)), insists(CreateEventW(nullptr, FALSE, FALSE, nullptr)),
        never(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!exited || !closed || !given_up || !farewell || !stays || !insists || !never || !news.lost || !news.leaving)
        return Fail(ErrorText(Text::Get(IDS_ERR_VM_CREATE), GetLastError()));

    // An installation has a window that only a preview shows (gui/Preview.h): nobody can click into it. Any other macOS
    // without its window has it all the same, hidden: "Show macOS" brings it (vmm/Picture.h). Not where the picture goes to a file.
    const bool unseen = !settings.window && HasDesktop() && (settings.installing || settings.frame.empty()), window = settings.window || unseen;
    if (unseen) SetEnvironmentVariableW(L"REIMS_VGPU_WINDOW_UNSEEN", settings.installing ? L"1" : L"hidden");

    std::optional<Curtain> curtain;
    if (window)
        curtain.emplace(
            Text::Get(settings.installing ? IDS_CURTAIN_INSTALLING : IDS_CURTAIN),
            Text::Get(settings.installing ? IDS_CURTAIN_INSTALLING_DETAIL : IDS_CURTAIN_DETAIL),
            settings.installing ? std::wstring() : Text::Get(IDS_TITLE_BOTH));

    // The order matters at the end: the devices let go of the machine, then it goes, then the device
    // host, then the devices.
    // A lost card is the exception (`leaves` below): what its threads may still use stays until the process ends.
    auto heldMemory = std::make_unique<Pci::GuestMemory>(settings.memoryMb);
    Pci::GuestMemory& memory = *heldMemory;
    Input::InputDevice input;
    auto heldGraphics = std::make_unique<Gpu::GraphicsDevice>(*library);
    Gpu::GraphicsDevice& graphics = *heldGraphics;
    const ScopeExit unwatched([] { Journal::Survive(nullptr); });  // before the card is given back, also when the start fails
    Audio::SoundDevice sound(Audio::Direction::Plays), microphone(Audio::Direction::Records);
    microphone.Allow(settings.shared.microphone);
    Guest::AgentDevice agent;
    if (auto opened = agent.Open(); !opened) return Fail(opened.error());
    Guest::SocketDevice sockets;
    if (auto opened = sockets.Open(); !opened) return Fail(opened.error());
    Share::FolderDevice folders;
    Bridges::Clipboard::Files clipped{
        .offer = [&](const std::vector<std::wstring>& files) { return folders.Offer(files, log); },
        .ways = {.room = Bridges::Clipboard::Room(), .roomInMac = {}, .find = {}}};
    if (!settings.installing) {
        std::error_code ignored;
        const std::filesystem::path& room = clipped.ways.room;
        std::filesystem::remove_all(room, ignored);  // of the last start
        std::filesystem::create_directories(room, ignored);
        if (std::filesystem::is_directory(room, ignored)) clipped.ways.roomInMac = folders.Lend(room);
    }
    if (auto opened = folders.Open(settings.shared.folders, log); !opened) return Fail(opened.error());  // also without any: one can come later
    Usb::Controller usb;
    if (auto opened = usb.Open(); !opened) return Fail(opened.error());
    const std::vector<Pci::Device*> devices{&graphics, &input, &sound, &agent, &sockets, &folders, &usb, &microphone};
    const auto plug = [&](const auto& device) { return usb.Plug(device); };
    const auto unplug = [&](const auto& device) { usb.Unplug(*device); };
    std::optional<Usb::Webcams> cameras;
    const auto giveCameras = [&](bool given) {
        cameras.reset();
        if (given && !settings.installing) cameras.emplace(plug, unplug, log);
    };
    std::optional<Usb::SmartCards> cards;
    const auto giveCards = [&](bool given) {
        cards.reset();
        if (given && !settings.installing) cards.emplace(plug, unplug);
    };
    std::shared_ptr<Usb::Bluetooth> bluetooth;
    const auto giveBluetooth = [&] {
        if (settings.installing) return;
        const bool wished = settings.sharing ? settings.sharing().bluetooth : settings.shared.bluetooth;
        const bool given = settings.bluetooth ? settings.bluetooth() : wished;
        if (wished && !given) say(Text::Get(IDS_LOG_NO_BLUETOOTH));
        if (given == (bluetooth != nullptr)) return;
        if (!given) return unplug(std::exchange(bluetooth, nullptr));
        bluetooth = std::make_shared<Usb::Bluetooth>();
        if (!plug(bluetooth)) say(Text::Get(IDS_ERR_USB_FULL));
    };
    std::optional<Usb::Lender> lender;
    Gpu::Options options;
    options.window = window;
    options.width = settings.width;
    options.height = settings.height;
    const auto drops = std::make_shared<Windows::DesktopDrops>();
    if (!settings.installing) {  // an installation needs nobody, and what a person chooses there could break it
        options.key = [&](std::uint16_t usage, bool down) { input.Key(usage, down); };
        options.pointer = [&, drops](std::uint32_t x, std::uint32_t y, std::uint32_t width, std::uint32_t height, std::uint32_t buttons) {
            if (drops->Moved({x, y, width, height})) input.Pointer(x, y, width, height, buttons);
        };
    }
    options.closed = [&] { SetEvent(closed.get()); };
    const auto pointer = std::make_shared<Windows::MacPointer>();
    options.cursor = [pointer](const RvgCursorGlyph& glyph) { pointer->Draw(glyph); };
    options.cursorShown = [pointer](bool shown) { pointer->Show(shown); };
    options.pictured = [&, drops] {
        if (curtain) curtain->Drop();
        if (const HWND picture = FindPicture(GetCurrentProcessId())) drops->Watch(picture);
    };
    graphics.Set(std::move(options));

    Network network(settings.mac, log);  // outlives the machines, the guest keeps its address when it restarts
    SerialLog serial;
    if (!settings.serial.empty())
        if (auto opened = serial.Open(settings.serial, log); !opened) return Fail(opened.error());
    Input::Typist typist(input);
    if (auto opened = typist.Open(); !opened) return Fail(opened.error());
    std::optional<Bridges::Drive> drive;
    std::mutex driving;  // settings change on one thread, macOS turns off on another
    Guest::Commands commands(agent, sockets, log, [&](Guest::Commands::Farewell what, const std::wstring& program) {
        if (what == Guest::Commands::Farewell::Stays) say(Text::Format(IDS_STAYS, program));
        if (settings.farewell) settings.farewell(what, program);
        if (what == Guest::Commands::Farewell::Stays) SetEvent(stays.get());
        const std::scoped_lock guard(driving);
        if (drive) drive->Rest(what == Guest::Commands::Farewell::Begins);
    });
    clipped.ways.find = [&](std::wstring_view file) {
        const std::unique_lock guard(driving, std::try_to_lock);  // it may come or go just now
        return guard && drive ? drive->Find(file) : std::wstring();
    };
    const auto out = std::make_shared<Windows::DragOut>(
        Bridges::MacFiles(agent, sockets, clipped.ways, L"drag"), [&](std::uint16_t usage, bool down) { input.Key(usage, down); }, log);
    if (!settings.installing) drops->Lead(out);
    std::unique_ptr<Windows::WindowDesk> desk;
    if (!settings.windowAgent.empty() && !settings.installing && HasDesktop()) {
        desk = std::make_unique<Windows::WindowDesk>(
            Windows::WindowDesk::Mac{
                .graphics = graphics,
                .input = input,
                .agent = agent,
                .sockets = sockets,
                .pointer = pointer,
                .drops = drops,
                .out = out,
                .folder = settings.folder,
                .helper = settings.windowAgent,
                .reveal =
                    [] {
                        const bool seen = PictureSeen(GetCurrentProcessId());
                        return ShowPicture(GetCurrentProcessId()) && !seen;
                    },
                .conceal = [] { HidePicture(GetCurrentProcessId()); },
                .offer = [&](const std::vector<std::wstring>& files) { return folders.Offer(files, log); }},
            log);
        if (auto opened = desk->Open(); !opened) return Fail(opened.error());
        commands.Apart([&](std::wstring app) { desk->Show(std::move(app)); });
        if (Guest::IsIdentifier(settings.open)) desk->Expect(settings.open);
    }
    if (auto opened = commands.Open(); !opened) return Fail(opened.error());

    // Windows may sleep meanwhile.
    std::atomic<ULONGLONG> slept = 0;
    const KernelHandle awake(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    HostSleep sleep(log, [&](ULONGLONG time) { slept += time; SetEvent(awake.get()); });
    ChannelWatch channels(log);

    std::optional<Bridges::Clipboard> clipboard;
    const auto shareClipboard = [&](bool shared) {
        clipboard.reset();
        if (!shared || !window || settings.installing) return;
        if (auto opened = clipboard.emplace(agent, sockets, clipped, log).Open(); !opened) say(opened.error());  // macOS runs without it too
    };
    shareClipboard(settings.shared.clipboard);
    const auto giveDrive = [&](bool given) {
        const std::scoped_lock guard(driving);
        drive.reset();
        if (!settings.network || settings.installing) return;
        if (auto opened = drive.emplace(agent, sockets, given, log).Open(); !opened) say(opened.error());
    };
    std::optional<Bridges::Location> location;
    const auto giveLocation = [&](bool given) {
        location.reset();
        if (settings.installing) return;
        if (auto opened = location.emplace(agent, sockets, given, log).Open(); !opened) say(opened.error());
    };
    std::optional<Bridges::Notices> notices;
    const auto giveNotices = [&](bool given) {
        notices.reset();
        if (!given || !desk) return;
        if (auto opened = notices
                              .emplace(
                                  Bridges::Notices::Mac{
                                      .agent = agent,
                                      .sockets = sockets,
                                      .folder = settings.folder,
                                      .helper = settings.windowAgent,
                                      .seen = [] { return PictureSeen(GetCurrentProcessId()); },
                                      .open = [&](std::wstring app) { desk->Show(std::move(app)); }},
                                  log)
                              .Open();
            !opened)
            say(opened.error());
    };
    // Only once the first machine runs: Hyper-V sets the security of COM for this process when it takes the
    // first device, and denies us the machine when somebody else has caused that before.
    std::optional<WM::Settings::Watch> changes;
    const auto connect = [&] {
        giveCameras(settings.shared.camera);
        giveCards(settings.shared.cards);
        giveDrive(settings.shared.drive);
        giveLocation(settings.shared.location);
        giveNotices(settings.shared.notices);
        if (!settings.installing) lender.emplace(settings.shared.usb, plug, unplug, log);
        if (settings.sharing) changes.emplace([&, shared = settings.shared]() mutable {
            const Shared before = std::exchange(shared, settings.sharing());
            if (shared.clipboard != before.clipboard) shareClipboard(shared.clipboard);
            if (shared.drive != before.drive) giveDrive(shared.drive);
            if (shared.camera != before.camera) giveCameras(shared.camera);
            if (shared.microphone != before.microphone) microphone.Allow(shared.microphone);
            if (shared.location != before.location) giveLocation(shared.location);
            if (shared.notices != before.notices) giveNotices(shared.notices);
            if (shared.cards != before.cards) giveCards(shared.cards);
            if (shared.bluetooth != before.bluetooth) say(Text::Get(IDS_LOG_BLUETOOTH_LATER));
            if (lender && shared.usb != before.usb) lender->Change(shared.usb);
            if (shared.folders == before.folders) return;
            folders.Change(shared.folders, log);
            say(Text::Get(IDS_LOG_FOLDERS));
        });
    };

    std::atomic<bool> fell = false;
    const auto tellPanic = [&](std::span<const std::uint64_t> parameters, const std::wstring& beginning) {
        fell = true;
        std::string text = ReadPanic(memory, parameters);
        if (text.empty()) text = ToUtf8(beginning);
        for (const auto line : std::views::split(std::string_view(text), '\n'))
            if (const std::string_view words(line); !words.empty()) say(L"panic: " + FromUtf8(words));
    };

    Asking asking(settings.ask);
    bool blind = false;  // the graphics card is lost, so nobody sees what macOS asks
    // Its driver may never answer again: a reset of our card waited 30 s for it and then ended the process, once in five losses.
    // So the card is left as it is, and macOS starts again in another process. An installation goes on without a picture.
    const auto leaves = [&] { return blind && !settings.installing; };
    const auto powerOff = [&] {
        for (Pci::Device* device : devices)
            if (device != &graphics || !leaves()) device->PowerOff();
    };

    // Our devices answer the processors of the machine, so they must not wait behind them.
    const DWORD usual = GetPriorityClass(GetCurrentProcess());
    SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS);
    const ScopeExit restore([&] { SetPriorityClass(GetCurrentProcess(), usual); });

    Outcome outcome;
    const std::uint64_t own = Gpu::OwnMemoryMb(settings.card);
    std::size_t way = NextWay(0, settings.memoryMb, own);
    std::wstring refusals;
    bool sounds = false, connected = false;
    std::uint32_t refusedStarts = 0;
    const ULONGLONG begin = GetTickCount64();
    for (std::uint32_t shortRuns = 0;;) {
        GUID guid{};
        if (const HRESULT hr = CoCreateGuid(&guid); FAILED(hr)) return Fail(ErrorText(Text::Get(IDS_ERR_VM_CREATE), static_cast<unsigned long>(hr)));
        const std::wstring id = GuidText(guid);
        Hcs::FileAccess access(id);
        for (const std::wstring& disk : settings.disks)
            if (auto granted = access.Grant(disk); !granted) return Fail(granted.error());
        if (!settings.guestState.empty())
            if (auto granted = access.Grant(settings.guestState); !granted) return Fail(granted.error());

        DeviceHost host;
        Hcs::System system;
        const auto end = [&]() -> Result<> {
            for (Pci::Device* device : devices)
                if (device != &graphics || !leaves()) device->Detach();
            auto terminated = system.Terminate();
            if (leaves()) host.handle = nullptr;
            else memory.Close();
            host.Close();
            system.Close();
            return terminated;
        };
        const auto failed = [&](const std::wstring& message) {
            (void)end();  // the first error is the one to report
            return Fail(message);
        };

        if (settings.network) {
            if (auto opened = network.Open(); !opened) {  // macOS runs without one too
                say(opened.error());
                for (const std::wstring& adapter : GreedyAdapters()) say(Text::Format(IDS_LOG_GREEDY, adapter));
            }
            else if (!connected) say(std::format(L"Network adapter {}", network.mac()));
        }

        if (serial.pipe().empty() && settings.talks && settings.talks()) {
            say(Text::Get(IDS_LOG_TALKS));
            if (auto opened = serial.Open({}, log); !opened) say(opened.error());
        }
        ResetEvent(exited.get());
        channels.Follow(guid);
        WM::Settings::Write(kMachineSetting, id);
        auto created = system.Create(id, Configuration(settings, network, serial, kWays[way]));
        for (std::size_t next; !created && (next = NextWay(way + 1, settings.memoryMb, own)) < std::size(kWays);) {
            refusals += std::format(L"; {} refused: {}", way + 1, created.error().substr(0, created.error().find(L'\n')));
            way = next;
            created = system.Create(id, Configuration(settings, network, serial, kWays[way]));
        }
        if (!created) return Fail(created.error());
        if (auto watched = system.Watch(exited.get(), log, tellPanic); !watched) return failed(watched.error());
        if (const HRESULT hr = HdvInitializeDeviceHostEx(system.get(), HdvDeviceHostFlagInitializeComSecurity, &host.handle); FAILED(hr))
            return failed(ErrorText(Text::Get(IDS_ERR_DEVICE), static_cast<unsigned long>(hr)));
        if (!std::exchange(sounds, true))
            for (Audio::SoundDevice* card : {&sound, &microphone})
                if (auto opened = card->Open(log); !opened) return failed(opened.error());
        for (Pci::Device* device : devices)
            if (auto attached = device->Attach(host.handle, memory); !attached) return failed(attached.error());

        const bool paged = kWays[way].memory == Way::Memory::Paged;
        memory.Demand(!paged);
        if (curtain) curtain->Raise();
        if (!paged) graphics.Prepare(memory);
        const ULONGLONG started = GetTickCount64();
        if (auto running = system.Start(); !running) {
            std::wstring why = std::move(running.error());
            const auto refuses = std::ranges::find_if(devices, [](const Pci::Device* device) { return !device->refusal().empty(); });
            if (refuses != std::end(devices)) {  // it knows better than Hyper-V
                why = (*refuses)->refusal();
                if (paged) return failed(why);
            }
            do if (++way == std::size(kWays)) return failed(why);
            while (kWays[way].memory != Way::Memory::Paged);
            say(Text::Format(IDS_LOG_MEMORY, why));
            (void)end();
            powerOff();
            continue;
        }
        if (!memory.open()) say(ErrorText(Text::Get(IDS_ERR_GUEST_MEMORY), static_cast<unsigned long>(memory.error())));
        say(std::format(L"Virtual machine {} started in {} ms, description {}{}", id, GetTickCount64() - started, way + 1, refusals));
        if (!std::exchange(connected, true)) {
            connect();
            typist.Start(settings.typing);
            std::string script = settings.script;
            if (desk && Guest::IsIdentifier(settings.open)) desk->Show(settings.open);
            else if (!settings.open.empty()) script = ToUtf8(Guest::OpenLine(settings.open)) + "\n" + script;
            commands.Start(std::move(script), settings.scriptAlways, settings.heard, settings.greeted);
        }
        giveBluetooth();
        sleep.Follow(&system);
        const ScopeExit alone([&] { sleep.Follow(nullptr); });

        const auto saveFrame = [&] {
            if (settings.frame.empty()) return;
            if (auto saved = graphics.SaveFrame(settings.frame); !saved) say(saved.error());
        };
        enum : DWORD { kExited, kClosed, kGivenUp, kFarewell, kLost, kLeaving, kTurnOff, kCut, kPicture, kAwake, kRefused, kAnswer, kPace, kStays, kInsists };
        const auto or_never = [&](HANDLE event) { return event ? event : never.get(); };
        const bool uncertain = settings.uncertain && settings.uncertain();
        HANDLE waits[]{
            exited.get(),
            closed.get(),
            given_up.get(),
            farewell.get(),
            news.lost.get(),
            news.leaving.get(),
            or_never(requests.turnOff),
            or_never(requests.cut),
            or_never(requests.picture),
            awake.get(),
            channels.refused(),
            uncertain ? agent.listening() : never.get(),
            or_never(requests.pace),
            settings.ask ? stays.get() : never.get(),
            insists.get()};
        const ULONGLONG limit = settings.seconds ? begin + settings.seconds * 1000ull : ULLONG_MAX;
        ULONGLONG patience = uncertain ? started + kPatienceMs : ULLONG_MAX;
        bool silent = false, refused = false;
        std::optional<std::uint64_t> reads = uncertain ? ReadsFrom(settings.disks.back()) : std::nullopt;
        ULONGLONG off = ULLONG_MAX;  // until then macOS turns off, when nothing may keep it on
        const auto turnOff = [&](bool question, bool firm = false) {
            if (!commands.TurnOff(question, firm || blind)) return false;
            if (firm || blind) off = GetTickCount64() + kFirmMs;
            return true;
        };
        for (bool running = true; running;) {
            const ULONGLONG now = GetTickCount64(), until = std::min({limit, patience, off});
            switch (WaitForMultipleObjects(
                static_cast<DWORD>(std::size(waits)), waits, FALSE, until == ULLONG_MAX ? INFINITE : static_cast<DWORD>(until > now ? until - now : 0))) {
            case WAIT_OBJECT_0 + kExited: outcome.end = Outcome::End::Guest; running = false; break;
            case WAIT_OBJECT_0 + kClosed:  // macOS asks in its own words and language; when it does not answer, we do
                if (settings.installing) asking.Ask(Question::Break, given_up.get());
                else if (settings.keeps && settings.keeps() && HidePicture(GetCurrentProcessId())) say(Text::Get(IDS_LOG_KEEPS));
                else if (!turnOff(true)) asking.Ask(Question::Cut, given_up.get());
                break;
            case WAIT_OBJECT_0 + kLost:
                if (std::exchange(blind, true)) break;
                say(Text::Get(IDS_LOG_LOST));
                if (!settings.installing) asking.Ask(Question::Lost, farewell.get());
                break;
            case WAIT_OBJECT_0 + kFarewell:
                outcome.again = true;
                // Who worked only with windows of single programs gets such a one back, not the whole desktop.
                if (const HWND picture = FindPicture(GetCurrentProcessId()); desk && !(picture && IsWindowVisible(picture))) outcome.open = desk->Front();
                if (!turnOff(false)) asking.Ask(Question::Cut, given_up.get());
                break;
            case WAIT_OBJECT_0 + kStays: asking.Ask(Question::Stays, insists.get()); break;
            case WAIT_OBJECT_0 + kInsists:
                if (!turnOff(false, true)) asking.Ask(Question::Cut, given_up.get());
                break;
            case WAIT_OBJECT_0 + kLeaving:  // Windows waits for us and shows why; the person may go on without
                ReturnPicture(GetCurrentProcessId());  // it waits only for programs with a window
                if (!settings.installing) turnOff(false);
                break;
            case WAIT_OBJECT_0 + kTurnOff:
                if (!turnOff(false)) say(Text::Get(IDS_NO_AGENT));
                break;
            case WAIT_OBJECT_0 + kPicture: saveFrame(); break;
            case WAIT_OBJECT_0 + kPace:
                graphics.WriteCounts();
                if (requests.paced) SetEvent(requests.paced);
                break;
            case WAIT_OBJECT_0 + kAwake:
                if (patience != ULLONG_MAX) patience += slept.exchange(0);
                commands.SetClock();
                break;
            case WAIT_OBJECT_0 + kRefused:  // the channels are opened before macOS writes to its disk
                if (WaitForSingleObject(agent.listening(), 0) == WAIT_OBJECT_0 || refusedStarts == kRefusedStarts) {
                    say(Text::Get(IDS_LOG_CHANNEL_LOST));
                    break;
                }
                refused = true;
                running = false;
                break;
            case WAIT_OBJECT_0 + kGivenUp: outcome.end = Outcome::End::Window; running = false; break;
            case WAIT_OBJECT_0 + kCut: outcome.end = Outcome::End::Stop; running = false; break;
            case WAIT_OBJECT_0 + kAnswer:
                waits[kAnswer] = never.get();
                patience = ULLONG_MAX;
                break;
            case WAIT_TIMEOUT:
                if (GetTickCount64() >= off) {
                    off = ULLONG_MAX;
                    asking.Ask(Question::Cut, given_up.get());
                    break;
                }
                silent = patience < limit;
                if (silent)
                    if (const auto now_read = ReadsFrom(settings.disks.back()); now_read && now_read != std::exchange(reads, now_read)) {
                        patience += kPatienceMs;  // a slow computer
                        silent = false;
                        break;
                    }
                if (silent) say(Text::Get(IDS_LOG_SILENT));
                else outcome.end = Outcome::End::Time;
                running = false;
                break;
            default: return failed(ErrorText(Text::Get(IDS_ERR_VM_START), GetLastError()));
            }
        }

        sleep.Follow(nullptr);
        if (refused) {  // the same start once more, so its boot disk stays as it is
            ++refusedStarts;
            say(Text::Get(IDS_LOG_CHANNEL_REFUSED));
            if (auto ended = end(); !ended) say(ended.error());
            powerOff();
            continue;
        }
        refusedStarts = 0;
        bool again = silent || (outcome.end == Outcome::End::Guest && system.restarted());
        if (again && !silent && commands.ends()) {  // a panic on the way, and macOS starts again after each
            say(Text::Get(IDS_LOG_FELL));
            again = false;
        }
        // One part of the installation ends without a word from the guest agent. That is no start that failed.
        if (settings.installing && settings.greeted && again && !silent && !fell.exchange(false) && GetTickCount64() - started > kStartMs) settings.greeted();
        // A system that cannot start restarts forever.
        if (!settings.asked || !settings.asked()) shortRuns = GetTickCount64() - started < kShortRunMs ? shortRuns + 1 : 0;
        if (again && shortRuns == kShortRuns) {
            say(Text::Get(IDS_LOG_RESTART_LOOP));
            again = false;
        }
        if (again && leaves()) {
            outcome.again = true;
            again = false;
        }
        if (!again && !leaves()) saveFrame();
        // A machine that ended by itself has nothing left to terminate.
        if (auto ended = end(); !ended && outcome.end != Outcome::End::Guest) say(ended.error());
        if (!again && settings.trouble)
            if (const std::wstring why = settings.trouble(); !why.empty()) return Fail(Text::Format(IDS_ERR_LOADER, why));
        if (!again && shortRuns == kShortRuns)
            if (const std::wstring why = serial.panic(); !why.empty()) return Fail(Text::Format(IDS_ERR_PANIC, why));
        powerOff();
        if (!again) break;
        ++outcome.restarts;
        if (settings.restarting)
            if (auto changed = settings.restarting(); !changed) return Fail(changed.error());
        say(Text::Get(IDS_LOG_RESTARTED));
    }

    // Nobody waits for the event of a lost card any more, so a fault while a good card is given back ends the process, as any other.
    // One that came since the last look counts as a loss: its thread stands still, and nothing may wait for it.
    if (!leaves()) {
        Journal::Survive(nullptr);
        if (WaitForSingleObject(news.lost.get(), 0) == WAIT_OBJECT_0) blind = true;
    }

    outcome.raised = graphics.raised();
    outcome.delivered = graphics.delivered();
    outcome.refused = graphics.refused();
    outcome.keysSent = input.sent();
    outcome.keysTaken = input.taken();
    outcome.framesPlayed = sound.moved();
    outcome.framesRecorded = microphone.moved();
    outcome.again = outcome.again && (outcome.end == Outcome::End::Guest || outcome.end == Outcome::End::Window);
    if (desk && !leaves()) {
        desk->Close();
    } else if (desk) {  // one of its threads may wait for the card as well
        const auto closed_down = std::make_shared<KernelHandle>(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        std::thread([closed_down, going = desk.get()] {
            going->Close();
            SetEvent(closed_down->get());
        }).detach();
        if (WaitForSingleObject(closed_down->get(), kCloseMs) != WAIT_OBJECT_0) (void)desk.release();
    }
    outcome.lost = leaves();
    if (outcome.lost) {
        HidePicture(GetCurrentProcessId());
        heldGraphics.release()->Abandon();
        (void)heldMemory.release();
    }
    outcome.clean = !outcome.lost && graphics.Release();
    return outcome;
}

}  // namespace WM::Vmm
