// WSmacOS © 2026 Marek Wesołowski - wesmar
// Single programs of macOS in windows of Windows. Their windows lie beside each other on the second display of macOS, which
// nobody sees. A program in macOS (guest/WindowAgent.m) puts them there, says where they are and does with them what the
// person does with those here; Pictures cuts them out of the display. Everything else is an ordinary window of Windows: its
// place on the screen, its button in the taskbar, Alt+Tab, the halves of the screen.
//
// Moving belongs to Windows: when macOS begins to move a window that the person drags, Windows takes the drag over and the
// window of macOS goes back to its place. The size belongs to macOS: Windows asks for one, and the window here takes the one
// that the program has given itself. Menus, tooltips and the like get windows of their own above that of their program.
//
// Nothing of this runs before the first Show, and macOS has no second display until then.
#pragma once
#include "gpu/GraphicsDevice.h"
#include "guest/Process.h"
#include "input/InputDevice.h"
#include "support/Json.h"
#include "windows/DesktopDrops.h"
#include "windows/Keys.h"
#include "windows/Pictures.h"
#include "windows/Kept.h"
#include "windows/Waiting.h"
#include <shellapi.h>
#include <atomic>
#include <deque>
#include <filesystem>
#include <map>
#include <set>

namespace WM::Windows {

// The pointer of macOS over its windows: the library tells it, the thread of the windows shows it.
class MacPointer {
public:
    void Draw(const RvgCursorGlyph& glyph);
    void Show(bool shown);
    void Tell(HWND window, UINT message);  // from now on, when it changes; nullptr: nobody
    [[nodiscard]] HCURSOR Now() const;     // nullptr: none is to be seen

private:
    using Shape = Unique<traits::NullIsInvalid<HCURSOR, [](HCURSOR shape) { DestroyCursor(shape); }>>;
    void Changed();

    mutable std::mutex m_lock;
    std::vector<Shape> m_shapes;  // the last one counts; the one before it may still be on the screen
    bool m_shown = true;
    HWND m_window = nullptr;
    UINT m_message = 0;
};

class WindowDesk {
public:
    struct Mac {
        Gpu::GraphicsDevice& graphics;
        Input::InputDevice& input;
        Guest::AgentDevice& agent;
        Guest::SocketDevice& sockets;
        std::shared_ptr<MacPointer> pointer;
        std::shared_ptr<DesktopDrops> drops;
        std::shared_ptr<DragOut> out;  // files of macOS
        std::filesystem::path folder;  // of the machine: the icons of its applications
        std::filesystem::path helper;  // the program for macOS
        std::function<bool()> reveal;  // macOS waits for a person: its whole picture comes; false: it was there
        std::function<void()> conceal;
        std::function<std::vector<std::wstring>(const std::vector<std::wstring>&)> offer;  // files of Windows; their paths in macOS
    };
    WindowDesk(Mac mac, LogFn log);
    ~WindowDesk();
    WindowDesk(const WindowDesk&) = delete;
    WindowDesk& operator=(const WindowDesk&) = delete;

    Result<> Open();
    void Close();  // before the graphics let go of the card
    // One that Show will be asked for as soon as macOS runs: a small window says so.
    void Expect(const std::wstring& app);
    // Opens an application, by its identifier. Its windows are shown here from now on, until macOS ends.
    void Show(std::wstring app);
    // The application whose window was in front last; empty: there was none.
    [[nodiscard]] std::wstring Front();

private:
    struct View;

    // The thread that talks with macOS.
    void Talk();
    bool Person();
    Result<> Serve();
    void Say(const Json::Object& what);
    void AskForPassword();
    void OfferMonitors();

    // The thread of the windows.
    void Run(HANDLE ready);
    static LRESULT CALLBACK Heard(HWND window, UINT message, WPARAM first, LPARAM second);
    LRESULT Hear(View& view, UINT message, WPARAM first, LPARAM second);
    void TakeNews();
    void Restore(std::wstring_view app);
    void Take(const Json::Value& state);
    void Make(View& view);
    [[nodiscard]] HWND OwnerOf(const View& view) const;
    [[nodiscard]] HMONITOR MonitorOf(std::uint64_t process) const;
    void Belong(View& view);
    void Stack();
    [[nodiscard]] bool Palette(HWND window) const;
    void Remove(std::uint32_t id);
    [[nodiscard]] static Place PlaceOf(HWND window);
    void Hang(View& view);         // a popup, where macOS has it
    void Fit(View& view);          // the window here gets the size of that in macOS
    void Cover(View& view, bool covers);  // the whole monitor, for the full screen of macOS, and back to its place
    void Ask(View& view, int width, int height);
    void Picture(const View& view);
    void Surround(View& view);     // its shadow, in a window of its own that lies around it
    void Bar();                    // the menu bar of the front application, above its window
    void Menus();
    [[nodiscard]] bool Hanging() const;
    void Zoom(View& view);
    void AskToEnd(std::uint32_t id);  // the application of this window, which does not answer
    [[nodiscard]] static std::wstring ShapeOf(const View& view);
    [[nodiscard]] std::shared_ptr<const Frame> FrameOf(const View& view) const;
    // Has macOS put sheets under the next window whose edge is not known yet, and looks at it.
    void Weigh();
    void Weighed(Image image);
    void Failed(View& view, std::wstring_view why);
    void WriteFramesNow();
    void EndWeighing();
    struct Spot {
        std::uint32_t x, y, buttons;  // on the second display
        SIZE first{};                 // or on the first one, which has this size
    };
    void Point(View& view, POINT at, std::uint32_t buttons);
    [[nodiscard]] Spot SpotOf(const View& view, POINT at, std::uint32_t buttons) const;  // while there is a second display
    bool Give(const Spot& spot);  // false: the cursor of macOS is not on this display yet
    void Pass(const Spot& spot);
    void GiveLate();
    // Files of Windows that the person lets go over a window: macOS sees a drag of its own, see guest/WindowAgent.m.
    void Dropped(View& view, HDROP files);
    struct Drop {
        std::vector<std::wstring> files;
        std::uint32_t x = 0, y = 0;  // on the second display
        std::wstring app;            // whose window it was; empty: it was over the whole desktop
        std::uint64_t since;
    };
    void Order(Drop drop);
    struct Carried {
        Spot spot;
        std::uint64_t ready = 0;  // when macOS was, for them
    };
    void BeginCarrying(const Spot& spot, bool left);
    void Carry(std::wstring_view state);
    void CarryOn();
    void Guide(int aside, std::uint32_t buttons);
    void EndCarrying(std::wstring_view how);
    void TakeOver(View& view);     // the drag that macOS has begun
    // Files of macOS under the mouse. Over another window here macOS goes on with them, over anything else Windows does. false: they are where they were
    bool Lead(const View& view);
    void Leave();
    [[nodiscard]] View* ViewOf(HWND window) const;
    [[nodiscard]] View* ParentOf(const View& popup);

    const Mac m_mac;
    LogFn m_log;
    KernelHandle m_end, m_wanted;
    std::mutex m_lock;                 // of the next eight
    std::deque<std::wstring> m_opens;  // applications that wait for the helper
    std::wstring m_frontApp;
    std::set<std::wstring> m_apps, m_awaited;  // those with windows here, and those that have been asked for one
    std::deque<Drop> m_drops;          // that are still to be told
    std::deque<Json::Value> m_news;    // of macOS, for the thread of the windows
    Guest::Stream* m_stream = nullptr;
    std::atomic<bool> m_locked = false;    // the screen of macOS
    std::atomic<bool> m_followed = false;  // the helper has been asked for because of the whole desktop
    std::atomic<bool> m_revealed = false;  // its whole picture is here only for the password
    std::vector<RvgDisplayCoord> m_sizes;  // of the monitors, as macOS knows them
    HWND m_messages = nullptr;         // set before anybody else asks for it

    // Of the thread of the windows:
    std::map<std::uint32_t, std::unique_ptr<View>> m_views;
    std::vector<std::uint32_t> m_order;  // the front one first
    Keys m_keys;
    std::uint32_t m_buttons = 0;
    std::deque<Spot> m_spots;  // that wait for the cursor
    std::uint64_t m_spotSince = 0;
    Spot m_last{};              // the last one of the person
    bool m_leaving = false;     // Windows drags files of macOS
    std::optional<Carried> m_carried;  // files that are let go now; the mouse is not the person's from the press to the release
    enum class Stage {
        Waiting,
        Hovering,
        Pressed,
        Moving
    } m_stage = Stage::Waiting;     // macOS makes ready; the mouse looks for the files, has them, moves with them
    int m_steps = 0;                // of the mouse that are left
    int m_sway = 1;                 // the pixel between two steps: to the side that is surely the same window
    std::uint32_t m_asked = 0;  // the number of the last question for a size
    std::uint32_t m_claimed = 0;  // the window that the person has brought to the front here
    ULONGLONG m_claimedAt = 0;
    std::set<std::uint32_t> m_minimized;  // by macOS
    bool m_fitting = false;  // the size is that of macOS already
    bool m_asks = false;     // there is a question about an application that does not answer
    SIZE m_room{};           // of the second display
    SIZE m_fit{};            // the monitor whose size macOS was asked to give it; none: all it can have
    double m_scale = 1;      // its pixels in a point
    std::uint32_t m_front = 0;  // the front window of macOS
    HWND m_active = nullptr;    // that of Windows, when it is one of these
    std::unique_ptr<View> m_bar;
    RECT m_menu{};              // the menus of the front application, on the second display
    bool m_covered = false;     // something else lies on the second display: nothing can be weighed
    bool m_barKeys = false;     // the keyboard is in the menu bar, see Menus
    bool m_barWanted = false;   // where it has no room above the window: the pointer has asked for it
    struct Weighing {
        std::uint32_t id = 0;
        bool front = false;
        RECT part{};
        enum Step { kBefore, kBlack, kWhite, kAgain, kGone } step = kBefore;
        bool laid = false;  // there is a sheet, or has been
        Image black, white;
        Spot stray{};  // the last point that was not as it should be: its colour instead of the buttons
    };
    std::optional<Weighing> m_weighing;
    Frames m_frames;                    // see ShapeOf
    std::filesystem::path m_framesFile;  // empty: no scale is known yet
    bool m_framesFresh = false;         // the file has not all of them
    std::shared_ptr<const Frame> m_menuFrame, m_windowCorners, m_popupCorners;
    Waiting m_waiting;
    std::optional<Pictures> m_pictures;
    std::thread m_talker, m_shower;
};

}  // namespace WM::Windows
