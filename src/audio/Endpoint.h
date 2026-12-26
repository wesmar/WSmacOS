// WSmacOS © 2026 Marek Wesołowski - wesmar
// A sound device of Windows in shared mode: the default one of its direction, whichever it is at the
// moment. Without one the time goes on at the right speed all the same: macOS takes its time from the
// sound card, and a film has to go on.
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
class Endpoint {
public:
    virtual ~Endpoint();
    Endpoint(const Endpoint&) = delete;
    Endpoint& operator=(const Endpoint&) = delete;

    void Open(const Format& format);
    void Start();
    void Stop();
    void Close();
    [[nodiscard]] bool open() const noexcept { return m_format.has_value(); }
    [[nodiscard]] bool connected() const noexcept { return m_client != nullptr; }
    [[nodiscard]] HRESULT refusal() const noexcept { return m_refusal; }  // why Windows gave no device
    // Without permission no device of Windows is touched, as if there were none.
    void Allow(bool allowed);

    // Signaled when there is something to do again: by the device, or by the timer when there is none.
    [[nodiscard]] HANDLE clock() const noexcept { return m_clock.get(); }
    [[nodiscard]] HANDLE timer() const noexcept { return m_timer.get(); }
    // Signaled when Windows has another default device: Follow() moves the sound there.
    [[nodiscard]] HANDLE changed() const noexcept;
    void Follow();

protected:
    // `buffer`: how much sound Windows keeps for us, in units of 100 ns.
    Endpoint(EDataFlow flow, REFERENCE_TIME buffer);

    // Takes from a device what the direction needs, and lets go of it.
    virtual HRESULT Attach(IAudioClient& client) = 0;
    virtual void Detach() = 0;
    // The sound on the way is lost, the count of frames begins anew.
    virtual void Empty() = 0;

    [[nodiscard]] const Format& format() const noexcept { return *m_format; }
    [[nodiscard]] IAudioClient* client() const noexcept { return m_client.Get(); }
    [[nodiscard]] bool running() const noexcept { return m_running; }
    [[nodiscard]] UINT64 Elapsed() const;  // without a device: frames since it runs

private:
    class Watcher;
    HRESULT Connect();
    void Run();
    void Disconnect();

    const EDataFlow m_flow;
    const REFERENCE_TIME m_buffer;
    KernelHandle m_clock, m_timer;
    Microsoft::WRL::ComPtr<Watcher> m_watcher;
    Microsoft::WRL::ComPtr<IMMDeviceEnumerator> m_devices;
    Microsoft::WRL::ComPtr<IAudioClient> m_client;
    std::optional<Format> m_format;
    bool m_running = false, m_allowed = true;
    HRESULT m_refusal = S_OK;
    LARGE_INTEGER m_begin{};
};

}  // namespace WM::Audio
