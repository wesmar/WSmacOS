// WSmacOS © 2026 Marek Wesołowski - wesmar
// The sound card of the machine: a virtio sound device (virtio 1.2, 5.14) with one stereo output.
// The driver is Apple's own, AppleVirtIOSound; the sound goes from the memory of the guest straight
// into the buffer of Windows.
#pragma once
#include "audio/Speaker.h"
#include "support/Common.h"
#include "virtio/VirtioDevice.h"
#include <deque>
#include <optional>
#include <thread>

namespace WM::Audio {

class SoundDevice final : public Virtio::VirtioDevice {
public:
    SoundDevice();
    ~SoundDevice() override;

    // After HdvInitializeDeviceHostEx, as the worker uses COM.
    Result<> Open(LogFn log);

    [[nodiscard]] std::uint64_t played() const noexcept { return m_played; }  // frames

private:
    struct Buffer {  // of the driver, with sound to play
        Virtio::Chain chain;
        UINT32 bytes, done = 0;
    };

    UINT32 ReadSettings(UINT64 offset) override;
    HANDLE Bell(UINT16 queue) const override;
    void Dropped() override;

    void Work();
    // With the lock of work() held:
    void Answer();
    UINT32 Obey(const Virtio::Chain& chain, UINT32& written);
    UINT32 SetParameters(const Virtio::Chain& chain);
    void Collect();
    void Play();
    void GiveBack(const Buffer& buffer, UINT32 status);

    LogFn m_log;
    KernelHandle m_end, m_asked, m_filled;
    std::optional<Speaker> m_speaker;  // the worker's
    std::optional<Format> m_format;
    bool m_playing = false;
    std::deque<Buffer> m_buffers;
    std::atomic<std::uint64_t> m_played = 0;
    std::jthread m_worker;
};

}  // namespace WM::Audio
