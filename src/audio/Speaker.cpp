// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "audio/Speaker.h"
#include <mmreg.h>
#include <wrl/implements.h>
#include <algorithm>

namespace WM::Audio {
namespace {

constexpr REFERENCE_TIME kBuffer = 200'000;  // 20 ms, in units of 100 ns
constexpr UINT32 kBuffersASecond = 50;       // the same without a device
constexpr LONG kPeriodMs = 10;

}  // namespace

class Speaker::Watcher final : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>, IMMNotificationClient> {
public:
    [[nodiscard]] HANDLE changed() const noexcept { return m_changed.get(); }
    IFACEMETHODIMP OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR) override {
        if (flow == eRender && role == eConsole) SetEvent(m_changed.get());
        return S_OK;
    }
    IFACEMETHODIMP OnDeviceStateChanged(LPCWSTR, DWORD) override { return S_OK; }
    IFACEMETHODIMP OnDeviceAdded(LPCWSTR) override { return S_OK; }
    IFACEMETHODIMP OnDeviceRemoved(LPCWSTR) override { return S_OK; }
    IFACEMETHODIMP OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }

private:
    KernelHandle m_changed{CreateEventW(nullptr, FALSE, FALSE, nullptr)};
};

Speaker::Speaker()
    : m_clock(CreateEventW(nullptr, FALSE, FALSE, nullptr)), m_timer(CreateWaitableTimerW(nullptr, FALSE, nullptr)), m_watcher(Microsoft::WRL::Make<Watcher>()) {
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&m_devices))))
        m_devices->RegisterEndpointNotificationCallback(m_watcher.Get());
}

Speaker::~Speaker() {
    Close();
    if (m_devices) m_devices->UnregisterEndpointNotificationCallback(m_watcher.Get());
}

HANDLE Speaker::changed() const noexcept { return m_watcher->changed(); }

void Speaker::Open(const Format& format) {
    Close();
    m_format = format;
    Connect();
}

bool Speaker::Connect() {
    WAVEFORMATEX format{};
    format.wFormatTag = m_format->real ? WAVE_FORMAT_IEEE_FLOAT : WAVE_FORMAT_PCM;
    format.nChannels = m_format->channels;
    format.nSamplesPerSec = m_format->rate;
    format.nBlockAlign = static_cast<WORD>(m_format->frame());
    format.nAvgBytesPerSec = m_format->rate * format.nBlockAlign;
    format.wBitsPerSample = m_format->bits;
    // Windows converts to the format of the device.
    constexpr DWORD kFlags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;

    Microsoft::WRL::ComPtr<IMMDevice> device;
    if (m_devices && SUCCEEDED(m_devices->GetDefaultAudioEndpoint(eRender, eConsole, &device)) &&
        SUCCEEDED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &m_client)) &&
        SUCCEEDED(m_client->Initialize(AUDCLNT_SHAREMODE_SHARED, kFlags, kBuffer, 0, &format, nullptr)) &&
        SUCCEEDED(m_client->SetEventHandle(m_clock.get())) && SUCCEEDED(m_client->GetBufferSize(&m_size)) && SUCCEEDED(m_client->GetService(IID_PPV_ARGS(&m_render))))
        return true;
    Disconnect();
    return false;
}

void Speaker::Disconnect() {
    if (m_client) m_client->Stop();
    CancelWaitableTimer(m_timer.get());
    m_render.Reset();
    m_client.Reset();
    m_size = m_waiting = 0;
}

void Speaker::Run() {
    if (m_client && SUCCEEDED(m_client->Start())) return;
    Disconnect();
    QueryPerformanceCounter(&m_begin);
    m_written = 0;
    LARGE_INTEGER due{};
    due.QuadPart = -10'000ll * kPeriodMs;
    SetWaitableTimer(m_timer.get(), &due, kPeriodMs, nullptr, nullptr, FALSE);
}

void Speaker::Start() {
    if (!m_format || m_running) return;
    m_running = true;
    Run();
}

void Speaker::Stop() {
    if (!std::exchange(m_running, false)) return;
    if (m_client) {
        m_client->Stop();
        m_client->Reset();
    }
    CancelWaitableTimer(m_timer.get());
    m_waiting = 0;
}

void Speaker::Close() {
    m_running = false;
    Disconnect();
    m_format.reset();
}

void Speaker::Follow() {
    if (!m_format) return;
    Disconnect();
    Connect();
    if (m_running) Run();
}

UINT64 Speaker::Elapsed() const {
    LARGE_INTEGER now{}, second{};
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&second);
    const UINT64 ticks = static_cast<UINT64>(now.QuadPart - m_begin.QuadPart), rate = m_format->rate, hz = static_cast<UINT64>(second.QuadPart);
    return ticks / hz * rate + ticks % hz * rate / hz;
}

UINT32 Speaker::Room() {
    if (!m_format) return 0;
    if (m_client) {
        if (SUCCEEDED(m_client->GetCurrentPadding(&m_waiting))) return m_size - m_waiting;
        Follow();  // the device is gone or has another format
        if (m_client) return m_size;
    }
    if (!m_running) return 0;
    const UINT64 played = Elapsed();
    m_written = std::max(m_written, played);
    m_waiting = static_cast<UINT32>(m_written - played);
    return m_format->rate / kBuffersASecond - std::min(m_waiting, m_format->rate / kBuffersASecond);
}

BYTE* Speaker::Begin(UINT32 frames) {
    BYTE* place = nullptr;
    return m_render && SUCCEEDED(m_render->GetBuffer(frames, &place)) ? place : nullptr;
}

void Speaker::End(UINT32 frames) {
    if (m_render) m_render->ReleaseBuffer(frames, 0);
    else m_written += frames;
    m_waiting += frames;
}

}  // namespace WM::Audio
