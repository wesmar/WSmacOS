// WSmacOS © 2026 Marek Wesołowski - wesmar
// The pictures in the windows of single Mac programs. macOS draws all of them on its second display, which nobody sees;
// the graphics library cuts the part under each window out of that picture, a pixel for a pixel, into a texture of
// Direct3D 11, and from there it goes into the window. Nothing leaves the graphics card on the way. When something on the
// display has changed, the card compares each cut with the one that is in the window, and only windows that differ are drawn.
//
// The second display is black where no window lies. So a pixel at the edge of a window is its color already weighted with
// how much of the pixel it covers, which is what Windows wants of a transparent picture. Only that share itself is missing.
// WindowDesk weighs it: macOS puts a black and then a white sheet under the window, and what shines through is the rest.
// That gives the corners and the shadow of macOS as they are, for this window in each size.
#pragma once
#include "gpu/GraphicsDevice.h"
#include "support/Handle.h"
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

namespace WM::Windows {

struct Image {
    std::uint32_t width = 0, height = 0;
    std::vector<std::uint32_t> pixels;  // 0xAARRGGBB, the first row first
    std::uint64_t serial = 0;           // which picture of the display: they are counted

    [[nodiscard]] std::uint32_t At(std::uint32_t x, std::uint32_t y) const { return pixels[std::size_t{y} * width + x]; }
};

// The edge of a window: its corners and what lies around it, its shadow above all. Colors already weighted with their share.
// The corners are as they are; what is between them is as the last column or row before it, whatever size the window has.
struct Frame {
    std::uint32_t margin = 0;            // the pixels around the window
    std::uint32_t across = 0, down = 0;  // the size of a corner, inside the window
    std::vector<std::uint32_t> pixels;   // four corners with their margins: 2 * (margin + down) rows of 2 * (margin + across)

    // Circles with this radius, in pixels, and nothing around them.
    static std::shared_ptr<const Frame> Round(double radius);
    // From pictures of a window with `margin` around it, over black, over white and over black again. `corner`: as much of the
    // window counts as a corner; 0: all of it, for one that has something in the middle of an edge. `radius`: of its corners,
    // 0: not known. Nullptr: the window has changed in the meantime.
    static std::shared_ptr<const Frame> Weigh(
        const Image& black, const Image& white, const Image& again, std::uint32_t margin, std::uint32_t corner, double radius);
};

struct Look {
    // kUnknown: its shape is not known yet; what is black is taken for nothing. kFull: fills the screen, and its corners with it.
    enum class Kind { kWindow, kUnknown, kMenuBar, kFull };

    HWND window = nullptr, shade = nullptr;             // the shade lies around the window; nullptr: none
    std::uint32_t x = 0, y = 0, width = 0, height = 0;  // on the second display
    bool live = false;                                  // false: the window keeps the picture it has
    Kind kind = Kind::kWindow;
    bool stretched = false;              // over all of its window, which may be a few pixels larger
    std::shared_ptr<const Frame> frame;  // nullptr: a rectangle
    COLORREF ink = 0, paper = 0;         // of a menu bar

    bool operator==(const Look&) const = default;
};

class Pictures {
public:
    Pictures(Gpu::GraphicsDevice& graphics, LogFn log);
    ~Pictures();
    Pictures(const Pictures&) = delete;
    Pictures& operator=(const Pictures&) = delete;

    Result<> Open();
    void Set(std::uint32_t id, Look look);
    void Drop(std::uint32_t id);  // its window goes; a picture that is still on its way to it is lost
    // This part of the display, of the first picture after the one with this number. One at a time: a second one takes the place
    // of the first. `done` runs on the thread of the pictures.
    void Read(const RECT& part, std::uint64_t after, std::function<void(Image)> done);

private:
    struct Card;     // the device of Direct3D and what all windows share
    struct Surface;  // of one window
    struct Landing;  // where the library says that it has drawn
    struct Entry {
        Look look;
        std::shared_ptr<Surface> surface;
        bool changed = true;  // drawn even when the cut is the same
    };
    struct Request {
        RECT part;
        std::uint64_t after;
        std::function<void(Image)> done;
    };

    void Work();
    // The way of a picture, each step after the card has done the one before. False: there is nothing to wait for.
    bool Cut();
    bool Compare();
    bool Show(bool compared);
    bool Failed(HRESULT hr);
    [[nodiscard]] HRESULT Draw(const Look& look, Surface& surface) const;
    [[nodiscard]] HRESULT Shade(const Look& look, Surface& surface) const;
    [[nodiscard]] HRESULT Deliver();
    Result<> Prepare(const Look& look, Surface& surface) const;

    Gpu::GraphicsDevice& m_graphics;
    LogFn m_log;
    KernelHandle m_end, m_shown, m_changed, m_compared, m_drawn;
    std::shared_ptr<Landing> m_landing;
    std::unique_ptr<Card> m_card;  // of the thread, with the next ones
    std::vector<Entry> m_cutting;
    std::shared_ptr<Surface> m_reading;
    std::optional<Request> m_answering;
    std::uint64_t m_serial = 1, m_cutSerial = 0;  // of what is on the display, and of what is being cut
    bool m_flying = false;  // the library draws
    bool m_told = false;
    std::mutex m_lock;
    std::map<std::uint32_t, Entry> m_entries;
    // Of windows that are gone. The end of a swap chain uses the context of the device, which is the thread's alone.
    std::vector<std::shared_ptr<Surface>> m_leaving;
    std::optional<Request> m_request;
    std::jthread m_thread;
};

}  // namespace WM::Windows
