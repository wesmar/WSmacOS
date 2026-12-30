// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "windows/WindowDesk.h"
#include "gui/Dialogs.h"
#include "guest/Commands.h"
#include "resources/resource.h"
#include "support/Text.h"
#include "windows/Taskbar.h"
#include <dwmapi.h>
#include <windowsx.h>
#include <algorithm>
#include <cmath>
#include <format>
#include <iterator>
#include <ranges>

#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "propsys.lib")
#pragma comment(lib, "shell32.lib")

namespace WM::Windows {
namespace {

using Microsoft::WRL::ComPtr;

constexpr wchar_t kClass[] = L"WSmacOS.MacWindow";
constexpr UINT kNews = WM_APP + 1, kPointer = WM_APP + 2, kStop = WM_APP + 3, kRead = WM_APP + 4, kDeaf = WM_APP + 5, kLeave = WM_APP + 6;
constexpr UINT_PTR kPatience = 1;     // the timer that ends a weighing for which no picture comes
constexpr UINT kPatienceMs = 700;
constexpr UINT_PTR kRest = 3;         // the timer until the next weighing, after one that failed
constexpr UINT kRestMs = 250;         // the first of these; each is twice as long as the one before
constexpr UINT_PTR kArrival = 2;      // the timer that runs only while the cursor of macOS is on its way to the display
constexpr UINT kArrivalMs = 15, kArrivalMostMs = 1500;
constexpr UINT_PTR kCarrying = 4;     // and the one that runs while files go into a window
constexpr UINT_PTR kGiveUp = 5;       // until the button comes up in macOS, see DragOut::Go
constexpr UINT kPatientMs = 20'000;    // the most until macOS is ready for files, and until it says what became of them; right after its start it is slow
constexpr UINT kPressedMs = 8000;      // the most until they move, for as long the mouse is not the person's
constexpr UINT kCarryMs = 40;          // one step of the mouse with them
constexpr int kHovers = 150;           // steps, the most until macOS notices the mouse over what it has to press
constexpr int kCarries = 15, kCarriesMost = 75;  // steps: a window takes only what has been over it for a moment, and a browser asks its page first
constexpr UINT kLeft = 1, kRight = 2, kMiddle = 4, kBackward = 8, kForward = 16;  // the buttons, as the library counts them
constexpr int kBorder = 6;            // where a window is sized, inside its edge, at 96 dots per inch
constexpr UINT kFineScale = 168;      // from 175 % on a point of macOS has two pixels
constexpr int kNotchPoints = 48;      // that a finer device than a wheel scrolls for as much as a notch
constexpr ULONGLONG kClaimMs = 1000;  // for macOS to bring a window to the front
constexpr ULONGLONG kSteadyMs = 10000;  // a helper that ran as long as this may be started again
constexpr LONG kStep = 32;            // from one new window to the next
constexpr LONG kReach = 96;           // so much of a window is on the screen at least, or nobody could take hold of it
constexpr LONG kNear = 8;             // a menu touches what it belongs to, nearly
constexpr double kWindowRadius = 26, kPopupRadius = 13;  // of macOS 26, in points; only until a window has been weighed
constexpr double kMargin = 80, kCorner = 64;             // of a frame, in points; the helper keeps the margin free around each window
constexpr double kBeside = 4;                           // so far from a window its shadow hides about half of what is behind it, never all
constexpr double kBelowBar = 60;      // what opens higher up on the display hangs from the menu bar
constexpr int kMenuLayer = 101, kModalLayer = 8;  // of macOS
constexpr int kTries = 8;             // to weigh a window that moves on
constexpr std::uint32_t kBarId = ~0u;
constexpr std::uint16_t kEscape = 0x29, kF2 = 0x3B, kArrowRight = 0x4F, kLeftControl = 0xE0;

// In these Ctrl is Control.
constexpr std::wstring_view kTerminals[]{L"com.apple.Terminal", L"com.googlecode.iterm2", L"net.kovidgoyal.kitty",
                                         L"org.alacritty",      L"com.mitchellh.ghostty", L"com.github.wez.wezterm"};

thread_local WindowDesk* t_desk = nullptr;  // of the thread of the windows

int UintOr(const Json::Value& value, int fallback = 0) { return static_cast<int>(std::lround(value.Double().value_or(fallback))); }
RECT Button(const Json::Value& place) {
    if (!place.IsArray() || place.Items().size() != 4) return {};
    const int x = UintOr(place.Items()[0]), y = UintOr(place.Items()[1]);
    return {x, y, x + UintOr(place.Items()[2]), y + UintOr(place.Items()[3])};
}
bool Is(const Json::Value& value) { return value.Bool().value_or(value.UInt().value_or(0) != 0); }
LONG Width(const RECT& r) { return r.right - r.left; }
LONG Height(const RECT& r) { return r.bottom - r.top; }
bool Touch(RECT a, const RECT& b) {
    InflateRect(&a, kNear, kNear);
    RECT both;
    return IntersectRect(&both, &a, &b) != FALSE;
}
bool Overlap(const RECT& a, const RECT& b) {
    RECT both;
    return IntersectRect(&both, &a, &b) != FALSE;
}

// Right over the other one, and no higher: windows of other programs may lie above both.
void PutOver(HWND window, HWND below, const RECT& at, UINT flags) {
    const HWND next = GetWindow(below, GW_HWNDPREV);
    SetWindowPos(
        window, next ? next : HWND_TOP, at.left, at.top, Width(at), Height(at),
        flags | SWP_NOACTIVATE | SWP_NOOWNERZORDER | (next == window ? SWP_NOZORDER : 0));
}

MONITORINFO About(HMONITOR monitor) {
    MONITORINFO info{sizeof info};
    GetMonitorInfoW(monitor, &info);
    return info;
}
RECT WorkArea(HMONITOR monitor) { return About(monitor).rcWork; }

HMONITOR MonitorOfPointer() {
    POINT at{};
    GetCursorPos(&at);
    return MonitorFromPoint(at, MONITOR_DEFAULTTONEAREST);
}

bool LightApps() {
    DWORD light = 0, size = sizeof light;
    return RegGetValueW(
               HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light,
               &size) != ERROR_SUCCESS ||
           light != 0;
}

}  // namespace

void MacPointer::Changed() {
    if (m_window) PostMessageW(m_window, m_message, 0, 0);
}

void MacPointer::Draw(const RvgCursorGlyph& glyph) {
    BITMAPV5HEADER header{};
    header.bV5Size = sizeof header;
    header.bV5Width = static_cast<LONG>(glyph.width);
    header.bV5Height = -static_cast<LONG>(glyph.height);  // the first row first
    header.bV5Planes = 1;
    header.bV5BitCount = 32;
    header.bV5Compression = BI_BITFIELDS;
    header.bV5RedMask = 0x00FF'0000;
    header.bV5GreenMask = 0x0000'FF00;
    header.bV5BlueMask = 0x0000'00FF;
    header.bV5AlphaMask = 0xFF00'0000;
    void* bits = nullptr;
    const Gdi<HBITMAP> color(CreateDIBSection(nullptr, reinterpret_cast<const BITMAPINFO*>(&header), DIB_RGB_COLORS, &bits, nullptr, 0));
    const Gdi<HBITMAP> mask(CreateBitmap(static_cast<int>(glyph.width), static_cast<int>(glyph.height), 1, 1, nullptr));
    if (!color || !mask || !bits) return;
    auto* const pixels = static_cast<std::uint8_t*>(bits);
    for (std::size_t i = 0; i + 3 < glyph.rgba_length; i += 4) {
        pixels[i] = glyph.rgba[i + 2];
        pixels[i + 1] = glyph.rgba[i + 1];
        pixels[i + 2] = glyph.rgba[i];
        pixels[i + 3] = glyph.rgba[i + 3];
    }
    ICONINFO kind{.fIcon = FALSE, .xHotspot = glyph.hot_spot.x, .yHotspot = glyph.hot_spot.y, .hbmMask = mask.get(), .hbmColor = color.get()};
    Shape shape(CreateIconIndirect(&kind));
    if (!shape) return;
    const std::scoped_lock guard(m_lock);
    if (m_shapes.size() > 1) m_shapes.erase(m_shapes.begin());
    m_shapes.push_back(std::move(shape));
    Changed();
}

void MacPointer::Show(bool shown) {
    const std::scoped_lock guard(m_lock);
    m_shown = shown;
    Changed();
}

void MacPointer::Tell(HWND window, UINT message) {
    const std::scoped_lock guard(m_lock);
    m_window = window;
    m_message = message;
}

HCURSOR MacPointer::Now() const {
    const std::scoped_lock guard(m_lock);
    if (!m_shown) return nullptr;
    return m_shapes.empty() ? LoadCursorW(nullptr, IDC_ARROW) : m_shapes.back().get();
}

struct WindowDesk::View {
    std::uint32_t id = 0;
    std::uint64_t process = 0;
    bool popup = false, middle = false, bar = false, sizable = false, live = false, terminal = false;
    bool held = false;         // macOS does not show it for a moment
    std::optional<WINDOWPLACEMENT> before;  // it covers its monitor, for the full screen of macOS: where it was
    std::wstring app, name, title;
    std::wstring key;          // under which its place is kept; empty: it has none of its own
    [[nodiscard]] bool above() const { return !popup && layer > 0; }  // a palette, or a question that the application waits for
    HWND window = nullptr, shade = nullptr;
    int layer = 0;
    RECT mac{};                // on the second display
    Place place;               // where it was at first, here
    RECT zoom{}, mini{};       // its green and its yellow button, in the window
    WPARAM pressed = 0;        // the one of these that the mouse went down on
    double corner = 0;         // the radius of its corners; 0: macOS does not say it
    std::shared_ptr<const Frame> frames[2];  // as weighed: behind others, and in front
    std::shared_ptr<const Frame> round;      // with that radius, before anything is weighed
    int tries = 0;             // to weigh it that have failed
    ULONGLONG rest = 0;        // until then there is no next one: macOS is busy, or the window moves
    void Again() { tries = 0; rest = 0; }
    std::uint32_t asked = 0;   // the number of the question for a size that macOS has not answered yet
    WPARAM edge = 0;           // which one the person drags, WMSZ_*
    bool moved = false;        // a popup that is not where macOS has it, because it would leave the screen
    HWND over = nullptr;       // of a popup: the window whose picture has its shadow already
    Dressed dressed;
};

WindowDesk::WindowDesk(Mac mac, LogFn log)
    : m_mac(std::move(mac)),
      m_log(std::move(log)),
      m_keys([this](std::uint16_t usage, bool down) { m_mac.input.Key(usage, down); }),
      m_waiting(m_mac.folder),
      m_pictures(std::in_place, m_mac.graphics, m_log) {}

WindowDesk::~WindowDesk() { Close(); }

Result<> WindowDesk::Open() {
    m_end.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    m_wanted.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    if (!m_end || !m_wanted) return Fail(ErrorText(L"CreateEvent", GetLastError()));
    m_mac.drops->Tell([this](std::vector<std::wstring> files) { Order({.files = std::move(files), .app = {}, .since = GetTickCount64()}); },
                       // Only the helper knows what the person drags in macOS. Before the first press nobody needs it.
                       [this] { if (!m_followed.exchange(true)) SetEvent(m_wanted.get()); });
    m_talker = std::thread([this] { Talk(); });
    return {};
}

void WindowDesk::Close() {
    m_mac.drops->Tell(nullptr);
    if (m_end) SetEvent(m_end.get());
    if (m_talker.joinable()) m_talker.join();  // it ends the thread of the windows
    m_pictures.reset();
}

void WindowDesk::Expect(const std::wstring& app) { m_waiting.For(app); }

void WindowDesk::Show(std::wstring app) {
    {
        const std::scoped_lock guard(m_lock);
        if (!m_apps.contains(app)) m_waiting.For(app);
        m_opens.push_back(std::move(app));
    }
    SetEvent(m_wanted.get());
}

// macOS learns the sizes of the monitors, for programs in full screen.
void WindowDesk::OfferMonitors() {
    std::vector<RvgDisplayCoord> sizes;
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR monitor, HDC, LPRECT, LPARAM list) -> BOOL {
        auto& found = *reinterpret_cast<std::vector<RvgDisplayCoord>*>(list);
        const RECT all = About(monitor).rcMonitor;
        const RvgDisplayCoord size{static_cast<std::uint16_t>(Width(all)), static_cast<std::uint16_t>(Height(all))};
        const bool known = std::ranges::any_of(found, [&](const RvgDisplayCoord& other) { return other.x == size.x && other.y == size.y; });
        if (!known && found.size() < 16) found.push_back(size);
        return TRUE;
    }, reinterpret_cast<LPARAM>(&sizes));
    const auto same = [](const RvgDisplayCoord& a, const RvgDisplayCoord& b) { return a.x == b.x && a.y == b.y; };
    const std::scoped_lock guard(m_lock);
    if (std::ranges::is_permutation(sizes, m_sizes, same)) return;
    if (!m_mac.graphics.OfferSecond(sizes) && m_log) m_log(L"windows: the card does not take the sizes of the monitors");
    m_sizes = std::move(sizes);
}

std::wstring WindowDesk::Front() {
    const std::unique_lock guard(m_lock, std::try_to_lock);  // after a fault in the driver nobody may ever give it back
    return guard ? m_frontApp : std::wstring();
}

void WindowDesk::Say(const Json::Object& what) {
    const std::string line = Json::WriteLine(what);
    const std::scoped_lock guard(m_lock);
    if (m_stream) m_stream->Write(line);
}

// macOS is locked, and somebody wants a program of it, or a window that is here already.
void WindowDesk::AskForPassword() {
    m_waiting.OverAll();
    if (m_mac.reveal && m_mac.reveal()) m_revealed = true;
}

void WindowDesk::Talk() {
    SetThreadDescription(GetCurrentThread(), L"WSmacOS talks with its windows");
    const HANDLE wanted[]{m_end.get(), m_wanted.get()}, there[]{m_end.get(), m_mac.agent.listening()};
    const auto comes = [](const HANDLE(&events)[2]) { return WaitForMultipleObjects(2, events, FALSE, INFINITE) == WAIT_OBJECT_0 + 1; };
    while (comes(wanted) && comes(there)) {
        // Without a person there are no windows. Where macOS asks for the password, it must be seen.
        if (m_mac.reveal && !Person()) {
            m_waiting.OverAll();
            m_mac.reveal();
        }
        if (!m_shower.joinable()) {
            if (auto opened = m_pictures->Open(); !opened && m_log) m_log(opened.error());
            const KernelHandle ready(CreateEventW(nullptr, TRUE, FALSE, nullptr));
            m_shower = std::thread([this, event = ready.get()] { Run(event); });
            WaitForSingleObject(ready.get(), INFINITE);
        }
        if (auto served = Serve(); !served) {
            m_waiting.OverAll();
            if (m_log) m_log(L"windows: " + served.error());
        }
    }
    if (!m_shower.joinable()) return;
    PostMessageW(m_messages, kStop, 0, 0);
    m_shower.join();
}

// Whether somebody is logged in, or will be without being asked.
bool WindowDesk::Person() {
    const auto process = Guest::Process::Start(
        m_mac.agent, m_mac.sockets,
        {.words =
             {L"/bin/sh", L"-c",
              L"[ $(stat -f %u /dev/console) -ge 500 ] || { [ -s /etc/kcpassword ] && defaults read /Library/Preferences/com.apple.loginwindow autoLoginUser; }"},
         .environment = {L"PATH=/usr/bin:/bin:/usr/sbin:/sbin"},
         .terminal = {}});
    if (!process) return true;
    process->in().Finish();
    const HANDLE events[]{m_end.get(), process->out().readable()};
    while (WaitForMultipleObjects(2, events, FALSE, INFINITE) == WAIT_OBJECT_0 + 1)
        if (!process->out().Read()) return process->ExitCode().value_or(0) == 0;
    return true;
}

Result<> WindowDesk::Serve() {
    std::string helper = FileBytes(m_mac.helper);
    if (helper.empty()) return Fail(ErrorText(m_mac.helper.wstring(), ERROR_FILE_NOT_FOUND));
    auto stream = m_mac.sockets.Expect();
    if (!stream) return Fail(stream.error());
    const std::wstring address = (*stream)->address();
    const auto process = Guest::Process::Start(
        m_mac.agent, m_mac.sockets,
        {.words = {L"/bin/sh", L"-c", Guest::kUntilDesktop + FromUtf8(EmbeddedText(IDR_WINDOWS)), L"windows", address.substr(address.rfind(L':') + 1)},
         .environment = {},
         .terminal = {}});
    if (!process) return Fail(process.error());
    process->in().Write(helper);
    process->in().Finish();

    const auto let = [&](Guest::Stream* now) {
        const std::scoped_lock guard(m_lock);
        m_stream = now;
    };
    let(stream->get());
    const std::uint64_t since = GetTickCount64();
    const ScopeExit over([&] {
        let(nullptr);
        m_locked = m_revealed = false;
        m_waiting.Ready(false);
        m_mac.graphics.ConnectSecond(false);
        const std::scoped_lock guard(m_lock);
        // The helper has ended, or its person has logged out: the windows come back with the next one.
        if (m_log && WaitForSingleObject(m_end.get(), 0) == WAIT_TIMEOUT)
            m_log(std::format(L"windows: the helper has ended after {} s, with {} applications", (GetTickCount64() - since) / 1000, m_apps.size()));
        if (GetTickCount64() - since <= kSteadyMs) {
            m_waiting.OverAll();
        } else if (WaitForSingleObject(m_end.get(), 0) == WAIT_TIMEOUT) {
            m_followed = false;
            m_apps.merge(m_awaited);
            m_opens.assign(m_apps.begin(), m_apps.end());
            if (!m_opens.empty()) SetEvent(m_wanted.get());
        }
        m_news.push_back(Json::Object{{L"windows", Json::Array{}}, {L"awake", false}});
        PostMessageW(m_messages, kNews, 0, 0);
    });
    const RECT room = WorkArea(MonitorFromPoint({}, MONITOR_DEFAULTTOPRIMARY));
    Say(
        {{L"scale", std::uint64_t{GetDpiForSystem() >= kFineScale ? 2u : 1u}},
         {L"most", Json::Array{static_cast<std::uint64_t>(Width(room)), static_cast<std::uint64_t>(Height(room))}}});

    enum : DWORD { kEnd, kWanted, kSaid };
    const HANDLE events[]{m_end.get(), m_wanted.get(), (*stream)->readable()};
    SetEvent(m_wanted.get());  // for those that are waiting
    std::string heard;
    bool asked = false, begun = false;
    for (DWORD event; (event = WaitForMultipleObjects(static_cast<DWORD>(std::size(events)), events, FALSE, INFINITE) - WAIT_OBJECT_0) != kEnd &&
                      event < std::size(events);) {
        if (event == kWanted) {
            std::deque<std::wstring> opens;
            std::deque<Drop> drops;
            {
                const std::scoped_lock guard(m_lock);
                opens.swap(m_opens);
                drops.swap(m_drops);
                m_awaited.insert(opens.begin(), opens.end());
                for (const std::wstring& app : opens) m_news.push_back(Json::Object{{L"restore", app}});
            }
            if (!opens.empty()) PostMessageW(m_messages, kNews, 0, 0);
            for (std::wstring& app : opens) Say({{L"open", std::move(app)}});
            if (!opens.empty()) {
                asked = true;
                if (m_locked) AskForPassword();
            }
            for (Drop& drop : drops) {
                Json::Array files;
                if (!m_locked && GetTickCount64() - drop.since < kPatientMs)
                    for (std::wstring& file : m_mac.offer(drop.files)) files.emplace_back(std::move(file));
                const bool given = !files.empty(), whole = drop.app.empty();
                if (!given || whole) {
                    const std::scoped_lock guard(m_lock);
                    m_news.push_back(Json::Object{{L"drag", given ? L"desktop" : L"gone"}});
                    PostMessageW(m_messages, kNews, 0, 0);
                }
                if (!given) continue;
                const DesktopDrops::Place on = whole ? m_mac.drops->Dropped() : DesktopDrops::Place{drop.x, drop.y};
                Json::Value to = whole ? Json::Value(Json::Array{std::uint64_t{on.width}, std::uint64_t{on.height}}) : Json::Value(std::move(drop.app));
                Say(
                    {{L"drop", Json::Object{
                                   {L"at", Json::Array{std::uint64_t{on.x}, std::uint64_t{on.y}}},
                                   {whole ? L"of" : L"app", std::move(to)},
                                   {L"files", std::move(files)}}}});
            }
            continue;
        }
        const auto bytes = (*stream)->Read();
        if (!bytes) break;  // macOS turned off, or its user has logged out
        heard += *bytes;
        std::size_t begin = 0;
        for (std::size_t end; (end = heard.find('\n', begin)) != heard.npos; begin = end + 1)
            if (auto news = Json::Parse(std::string_view(heard).substr(begin, end - begin))) {
                if (const auto locked = (*news)[L"locked"].Bool()) {
                    m_locked = *locked;
                    if (m_locked && asked && !begun) AskForPassword();  // it was so before this helper came
                    if (!m_locked && m_revealed.exchange(false) && m_mac.conceal) m_mac.conceal();
                }
                if (const auto times = (*news)[L"ready"].UInt()) {  // while a person logs in, macOS may miss a display that comes
                    begun = true;
                    if (*times) m_mac.graphics.ConnectSecond(false);
                    OfferMonitors();
                    const bool taken = m_mac.graphics.ConnectSecond(true);
                    m_waiting.Ready(true);
                    if (m_log) m_log(std::format(L"windows: the second display is {}, time {}", taken ? L"plugged in" : L"refused by the card", *times + 1));
                }
                if (Is((*news)[L"idle"])) m_mac.graphics.ConnectSecond(false);
                if (const Json::Value& carried = (*news)[L"carries"]; carried.IsArray()) {
                    std::vector<std::wstring> files;
                    for (const Json::Value& file : carried.Items())
                        if (auto path = file.String()) files.push_back(std::move(*path));
                    m_mac.out->Has(std::move(files));
                }
                const std::scoped_lock guard(m_lock);
                m_news.push_back(std::move(*news));
            }
        heard.erase(0, begin);
        PostMessageW(m_messages, kNews, 0, 0);
    }
    return {};
}

void WindowDesk::Run(HANDLE ready) {
    SetThreadDescription(GetCurrentThread(), L"WSmacOS windows");
    const bool initialized = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
    const HINSTANCE module = GetModuleHandleW(nullptr);
    const WNDCLASSEXW kind{
        .cbSize = sizeof kind, .lpfnWndProc = Heard, .hInstance = module, .hIcon = LoadIconW(module, MAKEINTRESOURCEW(IDI_APP)), .lpszClassName = kClass};
    RegisterClassExW(&kind);
    t_desk = this;
    m_messages = CreateWindowExW(0, kClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, module, nullptr);
    m_mac.pointer->Tell(m_messages, kPointer);
    SetEvent(ready);
    for (MSG message; GetMessageW(&message, nullptr, 0, 0) > 0;) DispatchMessageW(&message);
    m_mac.pointer->Tell(nullptr, 0);
    while (!m_views.empty()) Remove(m_views.begin()->first);
    WriteFramesNow();
    DestroyWindow(m_messages);
    t_desk = nullptr;
    if (initialized) CoUninitialize();
}

LRESULT CALLBACK WindowDesk::Heard(HWND window, UINT message, WPARAM first, LPARAM second) {
    WindowDesk* const desk = t_desk;
    if (desk && window == desk->m_messages) {
        if (message == kNews) {
            desk->TakeNews();
            return 0;
        }
        if (message == kStop) {
            PostQuitMessage(0);
            return 0;
        }
        if (message == kLeave) {
            desk->Leave();
            return 0;
        }
        if (message == WM_TIMER && first == kGiveUp) {
            KillTimer(window, kGiveUp);
            desk->m_last.buttons = 0;
            desk->Pass(desk->m_last);
            return 0;
        }
        if (message == kDeaf) {
            desk->AskToEnd(static_cast<std::uint32_t>(first));
            return 0;
        }
        if (message == kRead) {
            desk->Weighed(std::move(*std::unique_ptr<Image>(reinterpret_cast<Image*>(second))));
            return 0;
        }
        if (message == WM_TIMER && first == kArrival) {
            desk->GiveLate();
            return 0;
        }
        if (message == WM_TIMER && first == kCarrying) {
            desk->CarryOn();
            return 0;
        }
        if (message == WM_TIMER && first == kRest) {
            KillTimer(window, kRest);
            desk->Weigh();
            return 0;
        }
        if (message == WM_TIMER && first == kPatience) {
            if (desk->m_weighing)
                if (const auto view = desk->m_views.find(desk->m_weighing->id); view != desk->m_views.end())
                    desk->Failed(*view->second, L"its sheet does not come");
            desk->EndWeighing();
            return 0;
        }
        if (message == kPointer) {
            POINT at;
            GetCursorPos(&at);
            const HWND under = WindowFromPoint(at);
            if (under && GetWindowThreadProcessId(under, nullptr) == GetCurrentThreadId() &&
                SendMessageW(under, WM_NCHITTEST, 0, MAKELPARAM(at.x, at.y)) == HTCLIENT)
                SetCursor(desk->m_mac.pointer->Now());
            return 0;
        }
    }
    if (message == WM_NCCREATE)
        if (auto* const made = static_cast<View*>(reinterpret_cast<const CREATESTRUCTW*>(second)->lpCreateParams)) {
            made->window = window;
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(made));
        }
    auto* const view = reinterpret_cast<View*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    return desk && view ? desk->Hear(*view, message, first, second) : DefWindowProcW(window, message, first, second);
}

LRESULT WindowDesk::Hear(View& view, UINT message, WPARAM first, LPARAM second) {
    const HWND window = view.window;
    const auto usual = [&] { return DefWindowProcW(window, message, first, second); };
    const auto press = [&](std::uint32_t button, bool down) -> LRESULT {
        const std::uint32_t before = m_buttons;
        m_buttons = down ? m_buttons | button : m_buttons & ~button;
        m_keys.Spoil();
        if (button == kLeft && !down && m_mac.out->Carrying()) {
            // Beside all windows, before Windows has taken the files: macOS would let them go over another window on its display.
            if (POINT at; GetCursorPos(&at) && !ViewOf(WindowFromPoint(at))) {
                m_mac.out->GiveUp();
                if (!m_buttons) ReleaseCapture();
                SetTimer(m_messages, kGiveUp, DragOut::kGiveUpMs, nullptr);
                return 0;
            }
        }
        if (button == kLeft) m_mac.out->Nothing();
        if (down && std::exchange(m_barKeys, false)) Bar();
        if (down && !before) SetCapture(window);
        Point(view, {GET_X_LPARAM(second), GET_Y_LPARAM(second)}, m_buttons);
        if (!down && before && !m_buttons) ReleaseCapture();
        return 0;
    };
    switch (message) {
    case WM_MOUSEMOVE:
        if (m_leaving || (m_buttons & kLeft && m_mac.out->Carrying() && Lead(view))) return 0;
        Point(view, {GET_X_LPARAM(second), GET_Y_LPARAM(second)}, m_buttons);
        if (view.before) return 0;
        if (view.bar) {
            TRACKMOUSEEVENT leave{sizeof leave, TME_LEAVE, window, 0};
            TrackMouseEvent(&leave);
        } else if (!view.popup && !m_buttons) {
            const bool wanted = GET_Y_LPARAM(second) < (m_barWanted ? Height(m_menu) + kBorder : 2);
            if (wanted != std::exchange(m_barWanted, wanted)) Bar();
        }
        return 0;
    case WM_MOUSELEAVE:
        m_barWanted = false;
        Bar();
        return 0;
    // The green button is the one for the maximum: Windows shows its layouts over it, and macOS the signs in all three. The yellow one
    // is that of Windows too: the window goes into the taskbar at once, and nothing happens to it in macOS.
    case WM_NCMOUSEMOVE:
        // Over the green one macOS would open its own layouts beside those of Windows, so it sees the pointer on the yellow one.
        if ((first == HTMAXBUTTON || first == HTMINBUTTON) && !IsRectEmpty(&view.mini))
            Point(view, {(view.mini.left + view.mini.right) / 2, (view.mini.top + view.mini.bottom) / 2}, m_buttons);
        return usual();
    case WM_NCLBUTTONDOWN:
    case WM_NCLBUTTONDBLCLK:
        view.pressed = first;
        return first == HTMAXBUTTON || first == HTMINBUTTON ? 0 : usual();
    case WM_NCLBUTTONUP: {
        const bool same = std::exchange(view.pressed, 0) == first;
        if (first != HTMAXBUTTON && first != HTMINBUTTON) return usual();
        if (same && first == HTMAXBUTTON) Zoom(view);
        else if (same) ShowWindow(window, SW_MINIMIZE);
        return 0;
    }
    case WM_LBUTTONDOWN: return press(kLeft, true);
    case WM_LBUTTONUP: return press(kLeft, false);
    case WM_RBUTTONDOWN: return press(kRight, true);
    case WM_RBUTTONUP: return press(kRight, false);
    case WM_MBUTTONDOWN: return press(kMiddle, true);
    case WM_MBUTTONUP: return press(kMiddle, false);
    case WM_XBUTTONDOWN:
    case WM_XBUTTONUP:
        press(GET_XBUTTON_WPARAM(first) == XBUTTON1 ? kBackward : kForward, message == WM_XBUTTONDOWN);
        return TRUE;
    case WM_CAPTURECHANGED:
        if (m_buttons && !m_leaving) {  // somebody took the mouse away: for macOS the button is let go
            POINT at;
            GetCursorPos(&at);
            ScreenToClient(window, &at);
            Point(view, at, m_buttons = 0);
        }
        return 0;
    case WM_MOUSEWHEEL:
    case WM_MOUSEHWHEEL: {
        const bool across = message == WM_MOUSEHWHEEL;
        const int turned = GET_WHEEL_DELTA_WPARAM(first);
        const bool fine = turned % WHEEL_DELTA != 0;  // a touchpad
        m_keys.Spoil();
        POINT at{GET_X_LPARAM(second), GET_Y_LPARAM(second)};  // of the screen, unlike those of the other messages
        ScreenToClient(window, &at);
        Point(view, at, m_buttons);  // it may be here without having moved
        const int by = fine ? MulDiv(turned, kNotchPoints * 256, WHEEL_DELTA) : turned / WHEEL_DELTA;
        m_mac.graphics.Scroll(across ? 0 : by, across ? by : 0, fine);
        return 0;
    }
    case WM_SETCURSOR:
        if (LOWORD(second) != HTCLIENT) return usual();
        SetCursor(m_mac.pointer->Now());
        return TRUE;
    case WM_MOUSEACTIVATE: return view.popup ? MA_NOACTIVATE : MA_ACTIVATE;

    case WM_KEYDOWN:
    case WM_KEYUP:
    case WM_SYSKEYDOWN:
    case WM_SYSKEYUP:
        if (first == VK_F4 && (message == WM_SYSKEYDOWN || message == WM_SYSKEYUP)) {
            m_keys.Spoil();
            return usual();
        }
        // As the yellow button does it, see there.
        if (first == 'M' && message == WM_KEYDOWN && m_keys.Commands() && !IsRectEmpty(&view.mini)) {
            m_keys.Release();
            ShowWindow(window, SW_MINIMIZE);
            return 0;
        }
        // Full screen, as in programs of Windows; with the right Alt it is Option and Return, a new line in a cell of a table.
        if (first == VK_RETURN && message == WM_SYSKEYDOWN && !(HIWORD(second) & KF_REPEAT) && m_keys.Options()) {
            m_keys.Spoil();
            Say({{L"whole", std::uint64_t{view.id}}});
            return 0;
        }
        if (m_barKeys && message == WM_KEYDOWN && (first == VK_ESCAPE || ((first == VK_RETURN || first == VK_SPACE) && Hanging()))) {
            m_barKeys = false;
            Bar();
        }
        if (m_keys.Take(message, first, second, view.terminal)) Menus();
        return 0;
    case WM_SYSCHAR: return 0;
    case WM_KILLFOCUS:
        m_keys.Release();
        return 0;
    case WM_ACTIVATE:
        if (view.popup) return 0;
        if (LOWORD(first) == WA_INACTIVE) {
            m_active = nullptr;
            // An open menu of macOS would stay: it does not see that the person has gone elsewhere.
            const HWND other = reinterpret_cast<HWND>(second);
            const bool open = std::exchange(m_barKeys, false) ||
                              std::ranges::any_of(m_views, [](const auto& each) { return each.second->layer == kMenuLayer; });
            if (open && (!other || GetWindowThreadProcessId(other, nullptr) != GetCurrentThreadId()))
                for (const bool down : {true, false}) m_mac.input.Key(kEscape, down);
            Bar();
            return 0;
        }
        m_active = window;
        m_claimed = view.id;
        m_claimedAt = GetTickCount64();
        Say({{L"front", std::uint64_t{view.id}}});
        if (m_locked) AskForPassword();
        SetFocus(window);
        return 0;
    case WM_DPICHANGED:  // another monitor: a pixel of macOS stays one of Windows, and the icons are made anew
        if (!view.popup && !view.bar) view.dressed = Dress(view.window, view.app, view.name, m_mac.folder);
        return 0;
    case WM_DROPFILES:
        Dropped(view, reinterpret_cast<HDROP>(first));
        return 0;
    case WM_CLOSE:
        Say({{L"close", std::uint64_t{view.id}}});  // macOS may ask about unsaved work; the window here goes with that there
        return 0;

    case WM_NCDESTROY:  // the window it belonged to has gone, and Windows takes along what it owns; Hang makes it anew where macOS still has it
        if (m_pictures) m_pictures->Drop(view.id);
        if (view.shade) DestroyWindow(std::exchange(view.shade, nullptr));
        SetWindowLongPtrW(window, GWLP_USERDATA, 0);
        view.window = nullptr;
        return usual();

    case WM_NCCALCSIZE:
        if (!first) return usual();
        if (IsZoomed(window) && !view.before)
            reinterpret_cast<NCCALCSIZE_PARAMS*>(second)->rgrc[0] = WorkArea(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST));
        return 0;  // all of it is the picture of macOS
    case WM_NCACTIVATE: return TRUE;
    case WM_NCPAINT: return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT:
        ValidateRect(window, nullptr);
        return 0;
    case WM_NCHITTEST: {
        if (view.popup || view.before) return HTCLIENT;
        RECT all;
        GetWindowRect(window, &all);
        if (const POINT at{GET_X_LPARAM(second) - all.left, GET_Y_LPARAM(second) - all.top}; PtInRect(&view.mini, at)) return HTMINBUTTON;
        if (!view.sizable) return HTCLIENT;
        const int border = MulDiv(kBorder, static_cast<int>(GetDpiForWindow(window)), USER_DEFAULT_SCREEN_DPI), x = GET_X_LPARAM(second),
                  y = GET_Y_LPARAM(second);
        const auto close = [](int a, int b, int by) { return std::abs(a - b) < by; };
        if (const POINT at{x - all.left, y - all.top}; PtInRect(&view.zoom, at)) return HTMAXBUTTON;
        if (IsZoomed(window)) return HTCLIENT;
        const bool left = close(x, all.left, border), right = close(x, all.right - 1, border), top = close(y, all.top, border),
                   bottom = close(y, all.bottom - 1, border);
        const bool nearLeft = close(x, all.left, 2 * border), nearRight = close(x, all.right - 1, 2 * border), nearTop = close(y, all.top, 2 * border),
                   nearBottom = close(y, all.bottom - 1, 2 * border);
        if ((top && nearLeft) || (left && nearTop)) return HTTOPLEFT;
        if ((top && nearRight) || (right && nearTop)) return HTTOPRIGHT;
        if ((bottom && nearLeft) || (left && nearBottom)) return HTBOTTOMLEFT;
        if ((bottom && nearRight) || (right && nearBottom)) return HTBOTTOMRIGHT;
        return left ? HTLEFT : right ? HTRIGHT : top ? HTTOP : bottom ? HTBOTTOM : HTCLIENT;
    }
    case WM_SIZING: {  // the window keeps its size until macOS has the new one
        RECT& wanted = *reinterpret_cast<RECT*>(second);
        view.edge = first;
        Ask(view, static_cast<int>(Width(wanted)), static_cast<int>(Height(wanted)));
        GetWindowRect(window, &wanted);
        return TRUE;
    }
    case WM_EXITSIZEMOVE:
        if (std::exchange(view.edge, 0)) Say({{L"settle", std::uint64_t{view.id}}});
        return 0;
    case WM_SIZE:
        if (view.popup || first == SIZE_MINIMIZED) {
            Picture(view);
            return 0;
        }
        if (m_minimized.erase(view.id)) Say({{L"front", std::uint64_t{view.id}}});
        if (!m_fitting && !view.edge && !view.before && (LOWORD(second) != Width(view.mac) || HIWORD(second) != Height(view.mac)))
            Ask(view, LOWORD(second), HIWORD(second));
        Picture(view);
        return 0;
    case WM_WINDOWPOSCHANGED: {
        const LRESULT result = usual();
        if (!view.popup) {
            Surround(view);
            Bar();
        }
        return result;
    }
    case WM_DISPLAYCHANGE:
        OfferMonitors();
        if (view.before) Cover(view, true);
        return usual();
    case WM_SYSCOMMAND:
        if ((first & 0xFFF0) == SC_KEYMENU) return 0;  // Alt is a key of macOS here
        return usual();
    default: return usual();
    }
}

void WindowDesk::Point(View& view, POINT at, std::uint32_t buttons) {
    const bool ours = m_carried && m_stage != Stage::Waiting && (m_steps || m_stage != Stage::Moving);  // until the files are let go
    if (m_room.cx && !ours) Pass(m_last = SpotOf(view, at, buttons));
}

WindowDesk::Spot WindowDesk::SpotOf(const View& view, POINT at, std::uint32_t buttons) const {
    if (RECT all; view.before && GetClientRect(view.window, &all) && all.right && all.bottom) {
        at.x = MulDiv(at.x, Width(view.mac), all.right);
        at.y = MulDiv(at.y, Height(view.mac), all.bottom);
    }
    return {
        static_cast<std::uint32_t>(std::clamp(view.mac.left + at.x, 0L, m_room.cx - 1)),
        static_cast<std::uint32_t>(std::clamp(view.mac.top + at.y, 0L, m_room.cy - 1)), buttons};
}

// What comes while the cursor of macOS is still on its way to this display waits for it: a finger on the screen clicks at once.
void WindowDesk::Pass(const Spot& spot) {
    if (!m_spots.empty() && m_spots.back().buttons == spot.buttons) m_spots.back() = spot;
    else if (!m_spots.empty() || !Give(spot)) {
        if (m_spots.empty()) {
            m_spotSince = GetTickCount64();
            SetTimer(m_messages, kArrival, kArrivalMs, nullptr);
        }
        m_spots.push_back(spot);
    }
}

bool WindowDesk::Give(const Spot& spot) {
    const bool second = !spot.first.cx;
    const SIZE all = second ? m_room : spot.first;
    if (!m_mac.graphics.PointAt(second, spot.x, spot.y, spot.buttons)) return false;
    m_mac.input.Pointer(spot.x, spot.y, static_cast<std::uint32_t>(all.cx), static_cast<std::uint32_t>(all.cy), spot.buttons);
    return true;
}

void WindowDesk::GiveLate() {
    while (!m_spots.empty() && Give(m_spots.front())) m_spots.pop_front();
    if (GetTickCount64() - m_spotSince > kArrivalMostMs) m_spots.clear();
    if (m_spots.empty()) KillTimer(m_messages, kArrival);
}

WindowDesk::View* WindowDesk::ViewOf(HWND window) const {
    const auto view = std::ranges::find_if(m_views, [window](const auto& each) { return each.second->window == window; });
    return window && view != m_views.end() ? view->second.get() : nullptr;
}

bool WindowDesk::Lead(const View& view) {
    POINT at;
    if (!GetCursorPos(&at)) return false;
    const HWND under = WindowFromPoint(at);
    if (under == view.window) return false;
    if (View* const other = ViewOf(under)) {
        ScreenToClient(under, &at);
        Point(*other, at, m_buttons);
    } else {
        m_leaving = true;  // not from here: windows may go meanwhile, this one too
        PostMessageW(m_messages, kLeave, 0, 0);
    }
    return true;
}

void WindowDesk::Leave() {
    const DragOut::End end = m_mac.out->Go([this](HWND under) { return ViewOf(under) != nullptr; });
    m_leaving = false;
    POINT at;
    GetCursorPos(&at);
    const HWND under = WindowFromPoint(at);
    View* const view = ViewOf(under);
    if (end != DragOut::End::Back) m_buttons = 0;
    if (end == DragOut::End::Over || !view) {
        m_buttons = 0;
        SetTimer(m_messages, kGiveUp, DragOut::kGiveUpMs, nullptr);
        return;
    }
    ScreenToClient(under, &at);
    Point(*view, at, kLeft);
    if (end == DragOut::End::Back) SetCapture(under);
    else Point(*view, at, 0);
}

void WindowDesk::Dropped(View& view, HDROP files) {
    POINT at{};
    DragQueryPoint(files, &at);
    std::vector<std::wstring> taken = TakeFiles(files);
    if (!m_room.cx || view.popup) return;
    if (m_carried) {
        if (m_log) m_log(L"windows: files of Windows not taken, others are still on their way");
        return;
    }
    const Spot spot = SpotOf(view, at, 0);
    SetForegroundWindow(view.window);
    BeginCarrying(spot, static_cast<LONG>(spot.x) * 2 < view.mac.left + view.mac.right);
    Order({.files = std::move(taken), .x = spot.x, .y = spot.y, .app = view.app, .since = GetTickCount64()});
}

void WindowDesk::Order(Drop drop) {
    {
        const std::scoped_lock guard(m_lock);
        m_drops.push_back(std::move(drop));
    }
    SetEvent(m_wanted.get());
}

void WindowDesk::BeginCarrying(const Spot& spot, bool left) {
    m_carried = {.spot = spot};
    m_stage = Stage::Waiting;
    m_sway = left ? 1 : -1;
    SetTimer(m_messages, kCarrying, kPatientMs, nullptr);
}

void WindowDesk::Carry(std::wstring_view state) {
    if (state == L"desktop") {
        EndCarrying(L"left for others");
        const auto [x, y, width, height] = m_mac.drops->Dropped();
        return BeginCarrying({x, y, 0, {static_cast<LONG>(width), static_cast<LONG>(height)}}, x * 2 < width);
    }
    if (!m_carried) {  // too late
        if (state == L"ready") Say({{L"drop", false}});
        return;
    }
    if (state == L"ready") {
        m_stage = Stage::Hovering;
        m_steps = kHovers;
        m_carried->ready = GetTickCount64();
        SetTimer(m_messages, kCarrying, kCarryMs, nullptr);
        if (m_carried->spot.first.cx) m_mac.drops->Hold(true);
    } else if (state == L"felt") {
        m_stage = Stage::Pressed;
        SetTimer(m_messages, kCarrying, kPressedMs, nullptr);
        Guide(0, 0);
        Guide(0, kLeft);
    } else if (state == L"begun") {
        m_stage = Stage::Moving;
        m_steps = std::clamp(static_cast<int>((GetTickCount64() - m_carried->ready) / kCarryMs), kCarries, kCarriesMost);  // a busy Mac gets more time
        SetTimer(m_messages, kCarrying, kCarryMs, nullptr);
    } else EndCarrying(state);
}

void WindowDesk::CarryOn() {
    const bool moving = m_stage == Stage::Moving;
    if ((!moving && m_stage != Stage::Hovering) || !m_steps) {
        Say({{L"drop", false}});
        return EndCarrying(L"not taken in time");
    }
    const bool last = --m_steps == 0 && moving;  // let go exactly where it was meant
    if (last) SetTimer(m_messages, kCarrying, kPatientMs, nullptr);
    Guide(m_sway * (m_steps % 2), moving && !last ? kLeft : 0);
    if (last) m_mac.drops->Hold(false);
}

// The mouse of macOS, with the files.
void WindowDesk::Guide(int aside, std::uint32_t buttons) {
    m_carried->spot.buttons = buttons;
    Spot now = m_carried->spot;
    now.x += static_cast<std::uint32_t>(aside);
    Pass(now);
}

void WindowDesk::EndCarrying(std::wstring_view how) {
    KillTimer(m_messages, kCarrying);
    if (!m_carried) return;
    if (m_carried->spot.buttons) Guide(0, 0);
    m_mac.drops->Hold(false);
    m_carried.reset();
    if (m_log) m_log(std::format(L"windows: files of Windows {}", how));
}

void WindowDesk::Ask(View& view, int width, int height) {
    if (width <= 0 || height <= 0) return;
    view.asked = ++m_asked;
    Say({{L"size", Json::Array{std::uint64_t{view.id}, static_cast<std::uint64_t>(width), static_cast<std::uint64_t>(height), std::uint64_t{view.asked}}}});
}

void WindowDesk::TakeNews() {
    std::deque<Json::Value> news;
    {
        const std::scoped_lock guard(m_lock);
        news.swap(m_news);
    }
    for (const Json::Value& said : news) {
        if (const Json::Value& desk = said[L"desk"]; desk.IsObject()) {
            m_room = {UintOr(desk[L"width"]), UintOr(desk[L"height"])};
            if (const double scale = desk[L"scale"].Double().value_or(1); m_room.cx && (scale != m_scale || !m_windowCorners)) {
                m_scale = scale;
                m_windowCorners = Frame::Round(kWindowRadius * scale);
                m_popupCorners = Frame::Round(kPopupRadius * scale);
                m_menuFrame.reset();
                WriteFramesNow();
                m_framesFile = m_mac.folder / L"apps" / std::format(L"edges-{}.bin", std::lround(scale * 100));
                m_frames = ReadFrames(m_framesFile);
                for (const auto& [id, view] : m_views) {
                    view->frames[0].reset();
                    view->frames[1].reset();
                    view->Again();
                }
            }
            if (m_log)
                m_log(
                    m_room.cx ? std::format(L"windows: a display of {} x {} pixels, {} for a point", m_room.cx, m_room.cy, m_scale)
                              : std::wstring(L"windows: the second display is gone"));
        }
        if (said[L"windows"].IsArray()) Take(said);
        if (const auto awake = said[L"awake"].Bool())
            SetThreadExecutionState(ES_CONTINUOUS | (*awake ? ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED : 0));  // of this thread
        if (const auto id = said[L"zoom"].UInt())
            if (const auto view = m_views.find(static_cast<std::uint32_t>(*id)); view != m_views.end()) Zoom(*view->second);
        if (const auto app = said[L"restore"].String()) Restore(*app);
        if (const auto drag = said[L"drag"].String()) Carry(*drag);
        if (const auto id = said[L"deaf"].UInt()) PostMessageW(m_messages, kDeaf, static_cast<WPARAM>(*id), 0);
        if (const auto missing = said[L"missing"].String(); missing && m_log) m_log(Text::Format(IDS_ERR_APP_UNKNOWN, *missing));
        if (const auto trouble = said[L"trouble"].String(); trouble && m_log) m_log(L"windows: macOS refuses " + *trouble);
    }
}

// A program that is opened again while all of its windows are minimised: the front one comes back, as from the Dock. macOS knows
// nothing of those that only Windows has minimised, so it would open none.
void WindowDesk::Restore(std::wstring_view app) {
    HWND front = nullptr;
    for (const std::uint32_t id : m_order) {
        const auto view = m_views.find(id);
        if (view == m_views.end() || !view->second->window || view->second->popup || view->second->app != app) continue;
        if (!IsIconic(view->second->window)) return;
        if (!front) front = view->second->window;
    }
    if (!front) return;
    ShowWindow(front, SW_RESTORE);
    SetForegroundWindow(front);
}

// All windows of macOS there are, the front one first.
void WindowDesk::Take(const Json::Value& state) {
    struct Seen {
        View* view;
        const Json::Value* facts;
        bool fresh;
    };
    std::vector<Seen> seen;
    std::set<std::uint32_t> here;
    m_order.clear();
    SIZE fit = Is(state[L"full"]) ? m_fit : SIZE{};
    for (const Json::Value& facts : state[L"windows"].Items()) {
        const auto id = static_cast<std::uint32_t>(facts[L"id"].UInt().value_or(0));
        const auto known = m_views.find(id);
        if (Is(facts[L"away"])) {
            if (known == m_views.end()) continue;
            here.insert(id);
            if (!IsIconic(known->second->window)) {
                m_minimized.insert(id);
                ShowWindow(known->second->window, SW_SHOWMINNOACTIVE);
            }
            continue;
        }
        const bool popup = facts.StringOr(L"kind") == L"popup", fresh = known == m_views.end(), full = Is(facts[L"full"]);
        if (full && !Is(facts[L"held"])) {
            // In full screen there is nothing else on the display, so it becomes as large as the monitor. Until then the window waits.
            const HWND shown = known != m_views.end() ? known->second->window : nullptr;
            const HMONITOR monitor = shown ? MonitorFromWindow(shown, MONITOR_DEFAULTTONEAREST) : MonitorOf(facts[L"pid"].UInt().value_or(0));
            const RECT screen = About(monitor).rcMonitor;
            fit = {Width(screen), Height(screen)};
            if (UintOr(facts[L"width"]) > Width(screen) || UintOr(facts[L"height"]) > Height(screen)) {
                if (!fresh) {
                    here.insert(id);
                    m_order.push_back(id);
                    known->second->held = true;
                }
                continue;
            }
        }
        if (fresh && !popup && !Is(facts[L"placed"])) continue;  // on its way
        if (fresh) m_views[id] = std::make_unique<View>();
        View& view = *m_views[id];
        view.id = id;
        view.popup = popup;
        view.middle = Is(facts[L"middle"]);
        view.process = facts[L"pid"].UInt().value_or(0);
        view.sizable = Is(facts[L"sizable"]);
        view.held = Is(facts[L"held"]);
        view.app = facts.StringOr(L"app");
        view.name = facts.StringOr(L"name");
        view.layer = UintOr(facts[L"layer"]);
        view.zoom = Button(facts[L"zoom"]);
        view.mini = Button(facts[L"mini"]);
        view.terminal = std::ranges::contains(kTerminals, std::wstring_view(view.app));
        if (const double corner = facts[L"corner"].Double().value_or(0); corner != view.corner && !full) {
            view.corner = corner;
            view.round = corner > 0 ? Frame::Round(corner) : nullptr;
            view.frames[0].reset();
            view.frames[1].reset();
            view.Again();
        }
        const int x = UintOr(facts[L"x"]), y = UintOr(facts[L"y"]);
        const RECT mac{x, y, x + UintOr(facts[L"width"]), y + UintOr(facts[L"height"])}, before = std::exchange(view.mac, mac);
        if (view.asked && facts[L"done"].UInt().value_or(0) >= view.asked) view.asked = 0;
        if (!fresh && !popup && m_buttons & kLeft && GetCapture() == view.window && Width(before) == Width(mac) && Height(before) == Height(mac) &&
            (before.left != mac.left || before.top != mac.top))
            TakeOver(view);
        if (Width(before) != Width(mac) || Height(before) != Height(mac)) {
            view.Again();
            if (view.popup && view.layer != kMenuLayer) view.frames[0].reset();  // it may have an arrow
        }
        if (m_weighing && m_weighing->id == id && !fresh && !EqualRect(&before, &mac)) EndWeighing();
        here.insert(id);
        m_order.push_back(id);
        seen.push_back({&view, &facts, fresh});
    }
    if (fit.cx != m_fit.cx || fit.cy != m_fit.cy) {
        m_fit = fit;
        Say({{L"fit", Json::Array{static_cast<std::uint64_t>(fit.cx), static_cast<std::uint64_t>(fit.cy)}}});
    }
    {
        std::set<std::wstring> apps;
        for (const std::uint32_t id : here)
            if (const View& view = *m_views[id]; !view.popup && !view.app.empty()) apps.insert(view.app);
        const std::scoped_lock guard(m_lock);
        for (const std::wstring& app : apps) m_awaited.erase(app);
        m_apps = std::move(apps);
    }
    const std::uint64_t process = state[L"front"].UInt().value_or(0);
    const auto of = [&](bool above) {
        return std::ranges::find_if(
            m_order, [&, above](std::uint32_t id) { return !m_views[id]->popup && m_views[id]->above() == above && m_views[id]->process == process; });
    };
    const auto first = of(false) != m_order.end() ? of(false) : of(true);
    const std::uint32_t front = first == m_order.end() ? 0 : *first;
    const bool covered = Is(state[L"covered"]), uncovered = std::exchange(m_covered, covered) && !covered;
    if (std::exchange(m_front, front) != front || uncovered)
        for (const auto& [id, view] : m_views) view->Again();  // macOS has gone on: another chance
    const Json::Value& menu = state[L"menu"];
    m_menu = menu.IsArray() && menu.Items().size() == 3 ? RECT{UintOr(menu.Items()[0]), 0, UintOr(menu.Items()[1]), UintOr(menu.Items()[2])} : RECT{};
    std::vector<std::uint32_t> gone;
    for (const auto& [id, view] : m_views)
        if (!here.contains(id)) gone.push_back(id);
    for (const std::uint32_t id : gone) Remove(id);

    for (const bool above : {false, true})  // documents first, the others belong to them
        for (const Seen& each : seen) {
            View& view = *each.view;
            if (view.popup || view.above() != above) continue;
            std::wstring title = each.facts->StringOr(L"title");
            if (each.fresh) {
                const bool film = Is((*each.facts)[L"full"]);  // a browser has made it for this alone
                view.key = film ? std::wstring() : !above ? view.app : view.layer < kModalLayer ? view.app + L"|" + title : std::wstring();
                Make(view);
            } else if (above) {
                Belong(view);
            }
            Cover(view, Is((*each.facts)[L"full"]) || (view.before && view.held));
            if (view.title != title || each.fresh) {
                SetWindowTextW(view.window, (title.empty() ? view.name : title).c_str());
                view.title = std::move(title);
            }
            Fit(view);
        }
    for (const Seen& each : seen | std::views::reverse)  // a menu before those that open out of it
        if (each.view->popup) Hang(*each.view);

    // A window that is covered keeps the picture it had.
    for (auto under = m_order.begin(); under != m_order.end(); ++under) {
        View& view = *m_views[*under];
        view.live = !view.held && std::ranges::none_of(m_order.begin(), under, [&](std::uint32_t id) {
            const View& above = *m_views[id];
            return !above.held && Overlap(above.mac, view.mac) && (!above.popup || above.process != view.process || above.moved);
        });
        Picture(view);
    }
    for (const Seen& each : seen)
        if (const HWND window = each.view->window, owner = GetWindow(window, GW_OWNER); window && !IsWindowVisible(window) && !IsIconic(owner))
            ShowWindow(window, owner ? SW_SHOWNOACTIVATE : each.view->place.zoomed ? SW_SHOWMAXIMIZED : SW_SHOW);
    for (const Seen& each : seen | std::views::reverse) Surround(*each.view);
    Stack();
    Bar();
    Weigh();

    const ScopeExit there([&] {  // last, so that the front goes from the small window to the real one
        const std::scoped_lock guard(m_lock);
        for (const std::wstring& app : m_apps) m_waiting.Over(app);
    });
    // The front window of macOS is that of Windows, as long as the person works with windows of macOS.
    if (!m_front) return;
    {
        const std::scoped_lock guard(m_lock);
        m_frontApp = m_views[m_front]->app;
    }
    if (m_claimed == m_front) m_claimed = 0;
    if (m_claimed && GetTickCount64() - m_claimedAt < kClaimMs) return;
    m_claimed = 0;
    const HWND now = GetForegroundWindow(), window = m_views[m_front]->window;
    const bool ours = now && GetWindowThreadProcessId(now, nullptr) == GetCurrentThreadId();
    const bool fresh = std::ranges::any_of(seen, [&](const Seen& each) { return each.fresh && each.view->id == m_front; });
    if (now != window && (fresh || (ours && !Palette(now)))) SetForegroundWindow(window);
}

void WindowDesk::Make(View& view) {
    const RECT room = WorkArea(MonitorOfPointer());
    // In the middle, each next one a little further down.
    const LONG step = static_cast<LONG>(std::ranges::count_if(m_views, [](const auto& each) { return each.second->window && !each.second->popup; }) % 8) *
                      kStep;
    LONG x = std::max(room.left, room.left + (Width(room) - Width(view.mac)) / 2 + step),
         y = std::max(room.top, room.top + (Height(room) - Height(view.mac)) / 2 + step);
    // What lies above a document comes with it: a question in the middle, a palette at the side.
    const HWND owner = view.above() ? OwnerOf(view) : nullptr;
    if (RECT below; owner && GetWindowRect(owner, &below)) {
        const RECT screen = WorkArea(MonitorFromRect(&below, MONITOR_DEFAULTTONEAREST));
        const LONG wantedX = view.key.empty() ? (below.left + below.right - Width(view.mac)) / 2 : below.right - Width(view.mac) - kStep,
                   wantedY = below.top + (view.key.empty() ? (Height(below) - Height(view.mac)) / 3 : 3 * kStep);
        x = std::max(screen.left, std::min(wantedX, screen.right - Width(view.mac)));
        y = std::max(screen.top, std::min(wantedY, screen.bottom - Height(view.mac)));
    }
    // Or where the last window of this application was, as long as there is a screen.
    if (const auto last = view.key.empty() ? std::nullopt : ReadPlace(view.key)) {
        const RECT there{last->x, last->y, last->x + Width(view.mac), last->y + Height(view.mac)};
        if (const HMONITOR monitor = MonitorFromRect(&there, MONITOR_DEFAULTTONULL)) {
            const RECT work = WorkArea(monitor);
            x = std::clamp(there.left, work.left - Width(there) + kReach, work.right - kReach);
            y = std::clamp(there.top, work.top, work.bottom - kReach);
            while (std::ranges::any_of(m_views, [&](const auto& each) {
                RECT other;
                return each.second->window && !each.second->popup && GetWindowRect(each.second->window, &other) && other.left == x && other.top == y;
            })) {
                x += kStep;
                y += kStep;
            }
            view.place.zoomed = last->zoomed && view.sizable;
        }
    }
    // Some are larger than any screen in their first moment. What Windows keeps for a maximised window, to restore it, has to fit.
    const RECT spot{x, y, x + 1, y + 1}, work = WorkArea(MonitorFromRect(&spot, MONITOR_DEFAULTTONEAREST));
    const LONG width = std::min(Width(view.mac), Width(work)), height = std::min(Height(view.mac), Height(work));
    x = std::max(work.left, std::min(x, work.right - width));
    y = std::max(work.top, std::min(y, work.bottom - height));
    view.place.x = x;
    view.place.y = y;
    const DWORD style = view.sizable ? WS_OVERLAPPEDWINDOW : WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    m_fitting = true;
    const HWND window = CreateWindowExW(
        WS_EX_NOREDIRECTIONBITMAP | (view.above() ? 0 : WS_EX_APPWINDOW), kClass, L"", style, x, y, width, height, owner, nullptr, GetModuleHandleW(nullptr),
        &view);
    m_fitting = false;
    if (!window) {
        view.window = nullptr;
        if (m_log) m_log(ErrorText(L"windows: CreateWindowEx", GetLastError()));
        return;
    }
    AcceptFiles(window);
    // Its corners, its edge and its shadow are those of macOS.
    constexpr DWM_WINDOW_CORNER_PREFERENCE square = DWMWCP_DONOTROUND;
    constexpr COLORREF none = DWMWA_COLOR_NONE;
    constexpr DWMNCRENDERINGPOLICY policy = DWMNCRP_DISABLED;
    DwmSetWindowAttribute(window, DWMWA_WINDOW_CORNER_PREFERENCE, &square, sizeof square);
    DwmSetWindowAttribute(window, DWMWA_BORDER_COLOR, &none, sizeof none);
    DwmSetWindowAttribute(window, DWMWA_NCRENDERING_POLICY, &policy, sizeof policy);
    view.dressed = Dress(view.window, view.app, view.name, m_mac.folder);
    m_fitting = true;
    SetWindowPos(window, nullptr, x, y, width, height, SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);  // without a frame
    m_fitting = false;
}

// The document that a window above it belongs to: Windows keeps it over that one, and gives it no button in the taskbar.
HWND WindowDesk::OwnerOf(const View& view) const {
    HWND any = nullptr;
    for (const std::uint32_t id : m_order) {
        const View& other = *m_views.at(id);
        if (!other.window || other.popup || other.above() || other.process != view.process) continue;
        if (!IsIconic(other.window)) return other.window;
        if (!any) any = other.window;
    }
    return any;
}

void WindowDesk::Belong(View& view) {
    if (!view.window) return;
    if (const HWND owner = OwnerOf(view), now = GetWindow(view.window, GW_OWNER); owner != now) {
        SetWindowLongPtrW(view.window, GWLP_HWNDPARENT, reinterpret_cast<LONG_PTR>(owner));
        if (!owner || !now) ShowInTaskbar(view.window, !owner);
    }
}

// What belongs to a document lies over it, its shadow and its menu bar in the order of macOS, and no higher: other programs may
// be in front.
void WindowDesk::Stack() {
    std::map<HWND, HWND> tops;  // the highest one so far, for each document
    for (const std::uint32_t id : m_order | std::views::reverse) {
        const View& view = *m_views[id];
        const HWND owner = view.above() && view.window ? GetWindow(view.window, GW_OWNER) : nullptr;
        if (!owner) continue;
        auto& top = tops[owner];
        if (!top) {
            const auto document = std::ranges::find_if(m_views, [&](const auto& each) { return each.second->window == owner; });
            top = m_bar && GetWindow(m_bar->window, GW_OWNER) == owner   ? m_bar->window
                  : document != m_views.end() && document->second->shade ? document->second->shade
                                                                         : owner;
        }
        if (GetWindow(top, GW_HWNDPREV) != view.window) PutOver(view.window, top, {}, SWP_NOMOVE | SWP_NOSIZE);
        top = view.shade ? view.shade : view.window;
    }
}

// This window is above the documents of the front application, and the person works in it.
bool WindowDesk::Palette(HWND window) const {
    const auto front = m_views.find(m_front);
    return window && front != m_views.end() && std::ranges::any_of(m_views, [&](const auto& each) {
               return each.second->window == window && each.second->above() && each.second->process == front->second->process;
           });
}

void WindowDesk::Remove(std::uint32_t id) {
    const auto found = m_views.find(id);
    if (found == m_views.end()) return;
    if (m_weighing && m_weighing->id == id) EndWeighing();
    if (m_pictures) m_pictures->Drop(id);
    const std::unique_ptr<View> view = std::move(found->second);
    m_views.erase(found);
    m_minimized.erase(id);
    if (!view->window) return;
    if (!view->key.empty() && !view->before)
        if (const Place place = PlaceOf(view->window); place != view->place) WritePlace(view->key, place);
    for (const auto& [other, above] : m_views)  // they stay, until macOS closes them too
        if (above->above() && above->window && GetWindow(above->window, GW_OWNER) == view->window) {
            SetWindowLongPtrW(above->window, GWLP_HWNDPARENT, 0);
            ShowInTaskbar(above->window, true);
        }
    if (m_active == view->window) m_active = nullptr;
    if (m_bar && GetWindow(m_bar->window, GW_OWNER) == view->window) {  // it would go with the window
        m_pictures->Drop(kBarId);
        SetWindowLongPtrW(m_bar->window, GWLP_USERDATA, 0);
        DestroyWindow(m_bar->window);
        m_bar.reset();
    }
    if (view->shade) DestroyWindow(view->shade);
    SetWindowLongPtrW(view->window, GWLP_USERDATA, 0);
    DestroyWindow(view->window);
}

Place WindowDesk::PlaceOf(HWND window) {
    WINDOWPLACEMENT placement{.length = sizeof placement};
    GetWindowPlacement(window, &placement);
    // Its rectangle counts from the corner of the room that the taskbar leaves.
    MONITORINFO info{.cbSize = sizeof info};
    GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &info);
    return {placement.rcNormalPosition.left + info.rcWork.left - info.rcMonitor.left, placement.rcNormalPosition.top + info.rcWork.top - info.rcMonitor.top,
            placement.showCmd == SW_SHOWMAXIMIZED || (placement.showCmd == SW_SHOWMINIMIZED && placement.flags & WPF_RESTORETOMAXIMIZED)};
}

void WindowDesk::WriteFramesNow() {
    if (std::exchange(m_framesFresh, false) && !m_framesFile.empty()) WriteFrames(m_framesFile, m_frames);
}

WindowDesk::View* WindowDesk::ParentOf(const View& popup) {
    const auto self = std::ranges::find(m_order, popup.id);
    const bool ofBar = m_bar && popup.mac.top < kBelowBar * m_scale;
    View* any = nullptr;
    for (auto below = self == m_order.end() ? self : self + 1; below != m_order.end(); ++below) {
        View& view = *m_views[*below];
        if (!view.window || (view.popup ? view.process != popup.process : ofBar)) continue;
        if (!popup.middle && Touch(view.mac, popup.mac)) return &view;
        if (!any && !view.popup && view.process == popup.process) any = &view;
    }
    return ofBar ? m_bar.get() : any;
}

void WindowDesk::Hang(View& view) {
    View* const parent = ParentOf(view);
    if (!parent) return;
    POINT origin{};
    ClientToScreen(parent->window, &origin);
    LONG wantedX = origin.x + view.mac.left - parent->mac.left, wantedY = origin.y + view.mac.top - parent->mac.top;
    if (view.middle) {
        wantedX = origin.x + (Width(parent->mac) - Width(view.mac)) / 2;
        wantedY = origin.y + (Height(parent->mac) - Height(view.mac)) / 4;
    }
    const RECT room = WorkArea(MonitorFromWindow(parent->window, MONITOR_DEFAULTTONEAREST));
    const LONG x = std::max(room.left, std::min(wantedX, room.right - Width(view.mac))),
               y = std::max(room.top, std::min(wantedY, room.bottom - Height(view.mac)));
    view.moved = view.middle || parent->bar || x != wantedX || y != wantedY;
    view.over = view.moved ? nullptr : parent->window;
    if (!view.window) {
        const HWND owner = parent->popup ? GetWindow(parent->window, GW_OWNER) : parent->window;
        (void)CreateWindowExW(
            WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kClass, L"", WS_POPUP, x, y, Width(view.mac), Height(view.mac), owner, nullptr,
            GetModuleHandleW(nullptr), &view);
        return;
    }
    SetWindowPos(view.window, HWND_TOP, x, y, Width(view.mac), Height(view.mac), SWP_NOACTIVATE);
}

void WindowDesk::Fit(View& view) {
    if (!view.window || view.before || view.held || IsIconic(view.window) || IsZoomed(view.window) || (view.asked && !view.edge)) return;
    RECT now;
    GetWindowRect(view.window, &now);
    const LONG width = Width(view.mac), height = Height(view.mac);
    if (width == Width(now) && height == Height(now)) return;
    if (view.edge == WMSZ_LEFT || view.edge == WMSZ_TOPLEFT || view.edge == WMSZ_BOTTOMLEFT) now.left = now.right - width;
    if (view.edge == WMSZ_TOP || view.edge == WMSZ_TOPLEFT || view.edge == WMSZ_TOPRIGHT) now.top = now.bottom - height;
    m_fitting = true;
    SetWindowPos(view.window, nullptr, now.left, now.top, width, height, SWP_NOZORDER | SWP_NOACTIVATE);
    m_fitting = false;
}

// A window without a frame that is as large as the monitor: Windows lays it over the taskbar.
void WindowDesk::Cover(View& view, bool covers) {
    if (!view.window || (!covers && !view.before)) return;
    const auto style = [&](LONG_PTR now) { SetWindowLongPtrW(view.window, GWL_STYLE, now); };
    constexpr LONG_PTR kFrame = WS_CAPTION | WS_THICKFRAME;
    const LONG_PTR now = GetWindowLongPtrW(view.window, GWL_STYLE);
    if (covers) {
        if (IsIconic(view.window)) return;
        if (!view.before) {
            WINDOWPLACEMENT placement{.length = sizeof placement};
            GetWindowPlacement(view.window, &placement);
            view.before = placement;
            style(now & ~(kFrame | WS_MAXIMIZE));  // without this Windows would keep it above the taskbar
        }
        const RECT screen = About(MonitorFromWindow(view.window, MONITOR_DEFAULTTONEAREST)).rcMonitor;
        RECT at;
        GetWindowRect(view.window, &at);
        if (!EqualRect(&at, &screen))
            SetWindowPos(view.window, nullptr, screen.left, screen.top, Width(screen), Height(screen), SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        return;
    }
    WINDOWPLACEMENT before = *std::exchange(view.before, std::nullopt);
    style(now | WS_CAPTION | (view.sizable ? WS_THICKFRAME : 0));
    if (IsIconic(view.window)) {
        before.flags = before.showCmd == SW_SHOWMAXIMIZED ? WPF_RESTORETOMAXIMIZED : 0;
        before.showCmd = SW_SHOWMINNOACTIVE;
    } else if (before.showCmd != SW_SHOWMAXIMIZED) before.showCmd = SW_SHOWNOACTIVATE;
    m_fitting = true;  // Windows makes a maximised window small first, and macOS would do the same
    SetWindowPlacement(view.window, &before);
    SetWindowPos(view.window, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    m_fitting = false;
    RECT inside;
    if (before.showCmd == SW_SHOWMAXIMIZED && GetClientRect(view.window, &inside) && (inside.right != Width(view.mac) || inside.bottom != Height(view.mac)))
        Ask(view, inside.right, inside.bottom);
}

// Where the person has the windows of this application.
HMONITOR WindowDesk::MonitorOf(std::uint64_t process) const {
    const auto one = std::ranges::find_if(m_views, [&](const auto& each) {
        return each.second->process == process && each.second->window && !each.second->popup && !IsIconic(each.second->window);
    });
    return one == m_views.end() ? MonitorOfPointer() : MonitorFromWindow(one->second->window, MONITOR_DEFAULTTONEAREST);
}

void WindowDesk::Picture(const View& view) {
    if (!view.window || !m_pictures) return;
    const auto frame = FrameOf(view);
    const bool full = IsZoomed(view.window) || view.before;
    const bool weighed = m_weighing && m_weighing->laid && Overlap(m_weighing->part, view.mac);  // there are sheets under it
    const bool light = LightApps();
    m_pictures->Set(
        view.id, {.window = view.window,
                  .shade = full ? nullptr : view.shade,
                  .x = static_cast<std::uint32_t>(std::max(view.mac.left, 0L)),
                  .y = static_cast<std::uint32_t>(std::max(view.mac.top, 0L)),
                  .width = static_cast<std::uint32_t>(Width(view.mac)),
                  .height = static_cast<std::uint32_t>(Height(view.mac)),
                  .live = view.live && !weighed && !IsIconic(view.window),
                  .kind = view.bar ? Look::Kind::kMenuBar
                          : full   ? Look::Kind::kFull
                          : frame  ? Look::Kind::kWindow
                                   : Look::Kind::kUnknown,
                  .stretched = view.before.has_value(),
                  .frame = frame,
                  .ink = light ? RGB(0x1A, 0x1A, 0x1A) : RGB(0xFF, 0xFF, 0xFF),
                  .paper = light ? RGB(0xF9, 0xF9, 0xF9) : RGB(0x2C, 0x2C, 0x2C)});
}

// Windows with the same corners have the same frame. Where macOS does not say the radius, those of one application do.
std::wstring WindowDesk::ShapeOf(const View& view) { return view.corner > 0 ? std::format(L"{}", view.corner) : view.app; }

std::shared_ptr<const Frame> WindowDesk::FrameOf(const View& view) const {
    if (view.bar) return nullptr;
    if (view.popup) return view.layer != kMenuLayer ? view.frames[0] : m_menuFrame ? m_menuFrame : m_popupCorners;
    const bool front = view.id == m_front;
    if (view.frames[front]) return view.frames[front];
    if (view.frames[!front]) return view.frames[!front];
    for (const bool way : {front, !front})
        if (const auto known = m_frames.find({ShapeOf(view), way}); known != m_frames.end()) return known->second;
    return view.round ? view.round : m_windowCorners;
}

void WindowDesk::Surround(View& view) {
    const auto frame = FrameOf(view);
    if (!view.window || !frame || !frame->margin || !IsWindowVisible(view.window) || IsIconic(view.window) || IsZoomed(view.window) || view.before) {
        if (view.shade) ShowWindow(view.shade, SW_HIDE);
        return;
    }
    if (!view.shade) {
        view.shade = CreateWindowExW(
            WS_EX_NOREDIRECTIONBITMAP | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kClass, L"", WS_POPUP, 0, 0, 0, 0,
            view.popup ? nullptr : view.window, nullptr, GetModuleHandleW(nullptr), nullptr);
        SetLayeredWindowAttributes(view.shade, 0, 255, LWA_ALPHA);
        Picture(view);
    }
    RECT at;
    GetWindowRect(view.window, &at);
    InflateRect(&at, static_cast<int>(frame->margin), static_cast<int>(frame->margin));
    if (!view.popup) return PutOver(view.shade, view.window, at, SWP_SHOWWINDOW);
    // Where a menu lies over its window, the picture of the window has the shadow already: that of the menu goes behind the window.
    SetWindowPos(view.shade, view.over ? view.over : view.window, at.left, at.top, Width(at), Height(at), SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

// A menu of the menu bar is open.
bool WindowDesk::Hanging() const {
    return std::ranges::any_of(m_views, [&](const auto& each) { return each.second->popup && each.second->mac.top < kBelowBar * m_scale; });
}

// Alt alone, as in the programs of Windows: the keyboard goes to the menus. macOS has Control+F2 for that, which begins with
// the menu of the apple, and that one is not here. From there on the arrows and letters are its own: F goes to File.
void WindowDesk::Menus() {
    if (!m_bar || IsRectEmpty(&m_menu)) return;
    const bool ends = m_barKeys || Hanging();
    m_barKeys = !ends;
    Bar();
    const auto key = [&](std::uint16_t usage) {
        for (const bool down : {true, false}) m_mac.input.Key(usage, down);
    };
    if (ends) return key(kEscape);
    m_mac.input.Key(kLeftControl, true);
    key(kF2);
    m_mac.input.Key(kLeftControl, false);
    key(kArrowRight);
}

void WindowDesk::Bar() {
    const auto found = m_views.find(m_front);
    const HWND owner = found == m_views.end() ? nullptr : found->second->window;
    if (!owner || IsRectEmpty(&m_menu) || (m_active != owner && !Palette(m_active)) || IsIconic(owner) || !IsWindowVisible(owner)) {
        if (!m_bar) return;
        ShowWindow(m_bar->window, SW_HIDE);
        m_bar->live = false;
        return Picture(*m_bar);
    }
    if (!m_bar) {
        m_bar = std::make_unique<View>();
        m_bar->id = kBarId;
        m_bar->popup = m_bar->bar = true;
        if (!CreateWindowExW(
                WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kClass, L"", WS_POPUP, 0, 0, 0, 0, owner, nullptr, GetModuleHandleW(nullptr),
                m_bar.get()))
            return m_bar.reset();
    }
    if (GetWindow(m_bar->window, GW_OWNER) != owner) SetWindowLongPtrW(m_bar->window, GWLP_HWNDPARENT, reinterpret_cast<LONG_PTR>(owner));
    RECT at;
    GetWindowRect(owner, &at);
    const RECT room = WorkArea(MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST));
    const LONG gap = MulDiv(kBorder, static_cast<int>(GetDpiForWindow(owner)), USER_DEFAULT_SCREEN_DPI), width = Width(m_menu), height = Height(m_menu);
    const bool above = !IsZoomed(owner) && at.top - gap - height >= room.top;
    const LONG x = std::max(room.left, std::min(at.left + gap, room.right - width)), y = above ? at.top - gap - height : std::max(at.top, room.top) + gap / 2;
    m_bar->mac = m_menu;
    m_bar->live = above || m_barWanted || m_barKeys || Hanging();
    PutOver(m_bar->window, found->second->shade ? found->second->shade : owner, {x, y, x + width, y + height}, m_bar->live ? SWP_SHOWWINDOW : SWP_HIDEWINDOW);
    Picture(*m_bar);
}

void WindowDesk::Zoom(View& view) {
    if (view.window && view.sizable && !view.before) ShowWindow(view.window, IsZoomed(view.window) ? SW_RESTORE : SW_MAXIMIZE);
}

// As Windows asks about its own programs. The windows go on meanwhile, also this one may go.
void WindowDesk::AskToEnd(std::uint32_t id) {
    const auto view = m_views.find(id);
    if (view == m_views.end() || !view->second->window || std::exchange(m_asks, true)) return;
    const std::wstring name = view->second->name;
    if (m_log) m_log(L"windows: " + name + L" does not answer");
    if (Ui::Confirm(view->second->window, Text::Format(IDS_DEAF_HEADING, name), Text::Get(IDS_DEAF_MESSAGE), Text::Get(IDS_BTN_END), true))
        Say({{L"end", std::uint64_t{id}}});
    m_asks = false;
}

void WindowDesk::Weigh() {
    if (m_weighing || m_buttons || !m_pictures) return;
    const bool popups = std::ranges::any_of(m_order, [&](std::uint32_t id) { return m_views[id]->popup; });
    const ULONGLONG now = GetTickCount64();
    ULONGLONG next = 0;
    for (const std::uint32_t id : m_order) {
        const View& view = *m_views[id];
        const bool front = view.id == m_front, menu = view.popup && view.layer == kMenuLayer;
        if (!view.window || !view.live || view.asked || view.edge || view.tries >= kTries || IsIconic(view.window) || (popups && !view.popup)) continue;
        if (menu ? m_menuFrame != nullptr : view.frames[!view.popup && front] != nullptr) continue;
        const int margin = static_cast<int>(std::lround(kMargin * m_scale));
        RECT part = view.mac;
        InflateRect(&part, margin, margin);
        if (std::ranges::any_of(
                m_order, [&](std::uint32_t other) { return other != id && !m_views[other]->popup && !view.popup && Overlap(part, m_views[other]->mac); }))
            continue;
        if (part.left < 0 || part.right > m_room.cx || part.bottom > m_room.cy || (part.top < 0 && !view.popup)) continue;
        if (view.rest > now) {
            next = next ? std::min(next, view.rest) : view.rest;
            continue;
        }
        m_weighing = Weighing{
            .id = id,
            .front = front,
            .part = part,
            .step = view.popup ? Weighing::kBefore : Weighing::kBlack,
            .laid = false,
            .black = {},
            .white = {},
            .stray = {}};
        SetTimer(m_messages, kPatience, kPatienceMs, nullptr);
        RECT there = part;
        there.top = std::max(there.top, 0L);
        return m_pictures->Read(
            there, 0, [window = m_messages](Image image) { PostMessageW(window, kRead, 0, reinterpret_cast<LPARAM>(new Image(std::move(image)))); });
    }
    if (next) SetTimer(m_messages, kRest, static_cast<UINT>(next - now), nullptr);
}

void WindowDesk::Weighed(Image image) {
    if (!m_weighing || m_weighing->part.right - m_weighing->part.left != static_cast<LONG>(image.width)) return;
    Weighing& weighing = *m_weighing;
    const auto found = m_views.find(weighing.id);
    if (found == m_views.end()) return EndWeighing();
    View& view = *found->second;
    const std::uint32_t sheet = weighing.step == Weighing::kWhite ? 0x00FF'FFFF : 0;
    if (const auto missing = static_cast<std::uint32_t>(std::max(0L, -weighing.part.top)); missing) {  // above the display
        image.pixels.insert(image.pixels.begin(), std::size_t{missing} * image.width, sheet);
        image.height += missing;
    }
    const std::uint64_t serial = image.serial;
    const auto lies = [&](std::uint32_t color) {  // all around the outside of the picture there is this one
        const auto same = [&](std::uint32_t x, std::uint32_t y) {
            for (int shift = 0; shift < 24; shift += 8)
                if (std::abs(static_cast<int>(image.At(x, y) >> shift & 0xFF) - static_cast<int>(color >> shift & 0xFF)) > 6) {
                    weighing.stray = {x, y, image.At(x, y)};
                    return false;
                }
            return true;
        };
        for (std::uint32_t x = 0; x < image.width; ++x)
            if (!same(x, 0) || !same(x, image.height - 1)) return false;
        for (std::uint32_t y = 0; y < image.height; ++y)
            if (!same(0, y) || !same(image.width - 1, y)) return false;
        return true;
    };
    // macOS may have drawn the white sheet anew and not yet what lies around the window. No shadow is as dark as that.
    const auto light = [&] {
        const auto in = static_cast<std::uint32_t>(std::lround((kMargin - kBeside) * m_scale)), right = image.width - 1 - in, bottom = image.height - 1 - in;
        const auto lit = [&](std::uint32_t x, std::uint32_t y) { return (image.At(x, y) & 0xFF) >= 0x40 || (weighing.stray = {x, y, image.At(x, y)}, false); };
        for (std::uint32_t x = in; x <= right; ++x)
            if (!lit(x, in) || !lit(x, bottom)) return false;
        for (std::uint32_t y = in; y <= bottom; ++y)
            if (!lit(in, y) || !lit(right, y)) return false;
        return true;
    };
    const auto lay = [&](std::optional<std::uint64_t> color) {
        if (!std::exchange(weighing.laid, true))
            for (const auto& [id, each] : m_views) Picture(*each);  // they keep their last picture without it
        Json::Array what{std::uint64_t{weighing.id}};
        if (color) what.emplace_back(*color);
        Say({{L"back", std::move(what)}});
    };
    switch (weighing.step) {
    case Weighing::kBefore:
        weighing.step = Weighing::kBlack;
        lay(0);
        break;
    case Weighing::kBlack:
        if (!lies(0)) break;
        weighing.black = std::move(image);
        weighing.step = Weighing::kWhite;
        lay(1);
        break;
    case Weighing::kWhite:
        if (!lies(sheet) || !light()) break;
        weighing.white = std::move(image);
        weighing.step = Weighing::kAgain;
        lay(view.popup ? std::optional<std::uint64_t>(0) : std::nullopt);
        break;
    case Weighing::kAgain: {
        if (!lies(0)) break;
        const bool menu = view.popup && view.layer == kMenuLayer;
        const auto margin = static_cast<std::uint32_t>(std::lround(kMargin * m_scale)), corner = static_cast<std::uint32_t>(std::lround(kCorner * m_scale));
        const auto frame = Frame::Weigh(weighing.black, weighing.white, image, margin, view.popup && !menu ? 0 : corner, view.corner);
        if (!frame) {
            Failed(view, L"it does not keep still");
        } else if (menu) {
            m_menuFrame = frame;
        } else {
            view.frames[!view.popup && weighing.front] = frame;
            if (!view.popup && frame->across == corner && frame->down == corner) {
                m_frames[{ShapeOf(view), weighing.front}] = frame;
                m_framesFresh = true;
            }
        }
        if (!view.popup) return EndWeighing();
        weighing.step = Weighing::kGone;
        lay(std::nullopt);
        break;
    }
    case Weighing::kGone:
        if (!lies(0)) return EndWeighing();
    }
    RECT there = weighing.part;
    there.top = std::max(there.top, 0L);
    m_pictures->Read(
        there, serial, [window = m_messages](Image next) { PostMessageW(window, kRead, 0, reinterpret_cast<LPARAM>(new Image(std::move(next)))); });
}

void WindowDesk::Failed(View& view, std::wstring_view why) {
    view.rest = GetTickCount64() + (std::uint64_t{kRestMs} << view.tries);
    const auto& [x, y, color, first] = m_weighing->stray;
    if (++view.tries == kTries && m_log)
        m_log(
            std::format(
                L"windows: the shadow of a window of {} is not known after {} tries: {} (step {}, {:06X} at {}, {} of {} x {})", view.app, view.tries, why,
                static_cast<int>(m_weighing->step), color & 0xFF'FFFF, x, y, Width(m_weighing->part), Height(m_weighing->part)));
}

void WindowDesk::EndWeighing() {
    if (!m_weighing) return;
    KillTimer(m_messages, kPatience);
    Say({{L"back", Json::Array{std::uint64_t{m_weighing->id}}}});
    m_weighing.reset();
    for (const auto& [id, view] : m_views) {
        Picture(*view);
        Surround(*view);
    }
    Weigh();
}

void WindowDesk::TakeOver(View& view) {
    POINT at;
    GetCursorPos(&at);
    ScreenToClient(view.window, &at);
    Point(view, at, m_buttons = 0);
    ReleaseCapture();
    PostMessageW(view.window, WM_SYSCOMMAND, SC_MOVE | HTCAPTION, 0);
}

}  // namespace WM::Windows
