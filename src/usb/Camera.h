// WSmacOS © 2026 Marek Wesołowski - wesmar
// The camera of the computer as a USB camera (USB Video Class 1.1). macOS has the driver, and asks the
// person itself before a program may look. The pictures pass as Windows gives them. The camera is on
// only while macOS waits for pictures.
#pragma once
#include "support/Common.h"
#include "usb/Gadget.h"
#include <deque>
#include <functional>
#include <span>

namespace WM::Usb {

struct Mode {  // of a camera
    enum class Format { Nv12, Yuy2, Mjpeg } format;
    UINT16 width, height;
    std::vector<UINT32> intervals;  // between two pictures, in 100 ns, the shortest first

    [[nodiscard]] UINT32 bytes() const noexcept {  // of a picture; one of Mjpeg has no more
        const UINT32 pixels = static_cast<UINT32>(width) * height;
        return format == Format::Nv12 ? pixels * 3 / 2 : pixels * 2;
    }
};

// Where the pictures come from.
class Lens {
public:
    using PictureFn = std::function<void(std::span<const BYTE>)>;

    virtual ~Lens() = default;
    [[nodiscard]] virtual const std::wstring& name() const noexcept = 0;
    [[nodiscard]] virtual const std::vector<Mode>& modes() const noexcept = 0;
    // Pictures come until Close, by a thread of the lens. Neither waits for the camera.
    virtual void Open(const Mode& mode, UINT32 interval, PictureFn picture) = 0;
    virtual void Close() = 0;
};

class Camera final : public Gadget {
public:
    explicit Camera(std::unique_ptr<Lens> lens);
    ~Camera() override;

    void Abort(BYTE endpoint) override;
    void Reset() override;

private:
#pragma pack(push, 1)
    struct Wish {  // what macOS and the camera agree on (UVC 1.1, 4.3.1.1)
        UINT16 hint;
        BYTE format, frame;
        UINT32 interval;
        UINT16 keyFrames, pFrames, quality, window, delay;
        UINT32 pictureBytes, payloadBytes, clock;
        BYTE framing, preferred, oldest, newest;
    };
#pragma pack(pop)
    static_assert(sizeof(Wish) == 34);

    bool Answer(const Setup& setup, std::vector<BYTE>& data) override;
    void Move(std::shared_ptr<const Transfer> transfer) override;
    [[nodiscard]] const Mode& ModeOf(const Wish& wish) const;
    [[nodiscard]] Wish Settled(Wish wish) const;
    void Look();
    void Picture(std::span<const BYTE> picture);
    void Send();  // with m_lock held

    const std::unique_ptr<Lens> m_lens;
    std::vector<std::vector<const Mode*>> m_formats;  // as macOS counts them
    Wish m_probe{}, m_commit{};
    bool m_open = false;  // of the controller's calls, as the two above

    std::mutex m_lock;  // everything below
    std::deque<std::shared_ptr<const Transfer>> m_waiting;
    std::vector<BYTE> m_payload;  // header and picture that go out
    std::size_t m_sent = 0;
    BYTE m_toggle = 0;
};

}  // namespace WM::Usb
