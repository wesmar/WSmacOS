// WSmacOS © 2026 Marek Wesołowski - wesmar
// The sound output of Windows in shared mode: the default device, whichever it is at the moment.
// Without one the sound is played to nobody at the right speed: macOS takes its time from the sound
// card, and a film has to go on.
#pragma once
#include "support/Handle.h"
#include <Windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>
#include <optional>

namespace WM::Audio {

struct Format {
    UINT32 rate = 0;
    UINT16 channels = 0, bits = 0;
    bool real = false;  // floating point
    [[nodiscard]] UINT32 frame() const noexcept { return channels * bits / 8u; }
};

// Used by one thread, which has to be in a COM apartment.
class Speaker {
public:
    Speaker();
    ~Speaker();
    Speaker(const Speaker&) = delete;
    Speaker& operator=(const Speaker&) = delete;

    void Open(const Format& format);
    void Start();
    void Stop();
    void Close();
    [[nodiscard]] bool open() const noexcept { return m_format.has_value(); }
    [[nodiscard]] bool heard() const noexcept { return m_client != nullptr; }

    // How many frames may be written now, and how many written ones have not been played.
    [[nodiscard]] UINT32 Room();
    [[nodiscard]] UINT32 waiting() const noexcept { return m_waiting; }
    // The place for the next frames, no more than Room() said; nullptr when nobody hears them.
    [[nodiscard]] BYTE* Begin(UINT32 frames);
    void End(UINT32 frames);

    // Signaled when there is room again: by the device, or by the timer when there is none.
    [[nodiscard]] HANDLE clock() const noexcept { return m_clock.get(); }
    [[nodiscard]] HANDLE timer() const noexcept { return m_timer.get(); }
    // Signaled when Windows has another default device: Follow() moves the sound there.
    [[nodiscard]] HANDLE changed() const noexcept;
    void Follow();

private:
    class Watcher;
    bool Connect();
    void Run();
    void Disconnect();
    [[nodiscard]] UINT64 Elapsed() const;  // frames since m_begin

    KernelHandle m_clock, m_timer;
    Microsoft::WRL::ComPtr<Watcher> m_watcher;
    Microsoft::WRL::ComPtr<IMMDeviceEnumerator> m_devices;
    Microsoft::WRL::ComPtr<IAudioClient> m_client;
    Microsoft::WRL::ComPtr<IAudioRenderClient> m_render;
    std::optional<Format> m_format;
    bool m_running = false;
    UINT32 m_size = 0, m_waiting = 0;  // frames
    UINT64 m_written = 0;              // without a device: frames since m_begin
    LARGE_INTEGER m_begin{};
};

}  // namespace WM::Audio
