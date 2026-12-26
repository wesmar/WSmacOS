// WSmacOS © 2026 Marek Wesołowski - wesmar
// A sound card of the machine: a virtio sound device (virtio 1.2, 5.14) with one stereo stream. The
// driver is Apple's own, AppleVirtIOSound; the sound goes straight from the memory of the guest into the
// buffer of Windows.
//
// The machine has two of them, one that plays and one that records. In Windows these are two devices with
// two clocks as well, and a headset that needs a second to open its microphone must not stop the music.
#pragma once
#include "audio/Microphone.h"
#include "audio/Speaker.h"
#include "support/Common.h"
#include "virtio/VirtioDevice.h"
#include <deque>
#include <optional>
#include <thread>

namespace WM::Audio {

enum class Direction : BYTE { Plays, Records };

class SoundDevice final : public Virtio::VirtioDevice {
public:
    explicit SoundDevice(Direction direction);
    ~SoundDevice() override;

    // After HdvInitializeDeviceHostEx, as the worker uses COM.
    Result<> Open(LogFn log);

    // Whether the device of Windows may be used; without it the sound is silence. At any time.
    void Allow(bool allowed);

    [[nodiscard]] std::uint64_t moved() const noexcept { return m_moved; }  // frames played or recorded

private:
    struct Buffer {  // of the driver, with sound to play or room for some
        Virtio::Chain chain;
        UINT32 bytes, done = 0;
    };

    [[nodiscard]] bool records() const noexcept { return m_direction == Direction::Records; }
    [[nodiscard]] UINT16 line() const noexcept;  // the queue with the sound

    UINT32 ReadSettings(UINT64 offset) override;
    HANDLE Bell(UINT16 queue) const override;
    void Dropped() override;

    void Work();
    // With the lock of work() held:
    void Answer();
    UINT32 Obey(const Virtio::Chain& chain, UINT32& written);
    UINT32 SetParameters(const Virtio::Chain& chain);
    void Collect();
    void Move();
    void Play(const Buffer& buffer, UINT32 frames);
    void Record(const Buffer& buffer, UINT32 frames);
    void GiveBack(const Buffer& buffer, UINT32 status);

    LogFn m_log;
    const Direction m_direction;
    KernelHandle m_end, m_asked, m_filled;
    std::atomic<bool> m_allowed = true;
    // The worker's; one of the two, and m_endpoint is that one.
    std::optional<Speaker> m_speaker;
    std::optional<Microphone> m_microphone;
    Endpoint* m_endpoint = nullptr;
    std::optional<Format> m_format;
    bool m_moving = false;
    std::deque<Buffer> m_buffers;
    std::atomic<std::uint64_t> m_moved = 0;
    std::jthread m_worker;
};

}  // namespace WM::Audio
