// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "audio/Endpoint.h"
#include <mmreg.h>
#include <wrl/implements.h>
#include <utility>

namespace WM::Audio {
namespace {

constexpr LONG kPeriodMs = 10;

}  // namespace

class Endpoint::Watcher final : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>, IMMNotificationClient> {
public:
    explicit Watcher(EDataFlow flow) : m_flow(flow) {}
    [[nodiscard]] HANDLE changed() const noexcept { return m_changed.get(); }
    IFACEMETHODIMP OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR) override {
        if (flow == m_flow && role == eConsole) SetEvent(m_changed.get());
        return S_OK;
    }
    IFACEMETHODIMP OnDeviceStateChanged(LPCWSTR, DWORD) override { return S_OK; }
    IFACEMETHODIMP OnDeviceAdded(LPCWSTR) override { return S_OK; }
    IFACEMETHODIMP OnDeviceRemoved(LPCWSTR) override { return S_OK; }
    IFACEMETHODIMP OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }

private:
    const EDataFlow m_flow;
    KernelHandle m_changed{CreateEventW(nullptr, FALSE, FALSE, nullptr)};
};

Endpoint::Endpoint(EDataFlow flow, REFERENCE_TIME buffer)
    : m_flow(flow), m_buffer(buffer), m_clock(CreateEventW(nullptr, FALSE, FALSE, nullptr)), m_timer(CreateWaitableTimerW(nullptr, FALSE, nullptr)),
      m_watcher(Microsoft::WRL::Make<Watcher>(flow)) {
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&m_devices))))
        m_devices->RegisterEndpointNotificationCallback(m_watcher.Get());
}

Endpoint::~Endpoint() {
    if (m_devices) m_devices->UnregisterEndpointNotificationCallback(m_watcher.Get());
}

HANDLE Endpoint::changed() const noexcept { return m_watcher->changed(); }

void Endpoint::Open(const Format& format) {
    Close();
    m_format = format;
    m_refusal = Connect();
}

HRESULT Endpoint::Connect() {
    if (!m_allowed) return S_FALSE;
    if (!m_devices) return E_NOINTERFACE;
    WAVEFORMATEX format{};
    format.wFormatTag = m_format->real ? WAVE_FORMAT_IEEE_FLOAT : WAVE_FORMAT_PCM;
    format.nChannels = m_format->channels;
    format.nSamplesPerSec = m_format->rate;
    format.nBlockAlign = static_cast<WORD>(m_format->frame());
    format.nAvgBytesPerSec = m_format->rate * format.nBlockAlign;
    format.wBitsPerSample = m_format->bits;
    // Windows converts between this and the format of the device.
    constexpr DWORD kFlags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;

    Microsoft::WRL::ComPtr<IMMDevice> device;
    HRESULT hr = m_devices->GetDefaultAudioEndpoint(m_flow, eConsole, &device);
    if (SUCCEEDED(hr)) hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &m_client);
    if (SUCCEEDED(hr)) hr = m_client->Initialize(AUDCLNT_SHAREMODE_SHARED, kFlags, m_buffer, 0, &format, nullptr);
    if (SUCCEEDED(hr)) hr = m_client->SetEventHandle(m_clock.get());
    if (SUCCEEDED(hr)) hr = Attach(*m_client.Get());
    if (FAILED(hr)) Disconnect();
    return hr;
}

void Endpoint::Disconnect() {
    if (m_client) m_client->Stop();
    CancelWaitableTimer(m_timer.get());
    Detach();
    m_client.Reset();
    Empty();
}

void Endpoint::Run() {
    if (m_client) {
        if (const HRESULT hr = m_client->Start(); SUCCEEDED(hr)) return;
        else m_refusal = hr;
    }
    Disconnect();
    QueryPerformanceCounter(&m_begin);
    LARGE_INTEGER due{};
    due.QuadPart = -10'000ll * kPeriodMs;
    SetWaitableTimer(m_timer.get(), &due, kPeriodMs, nullptr, nullptr, FALSE);
}

void Endpoint::Start() {
    if (!m_format || m_running) return;
    m_running = true;
    Run();
}

void Endpoint::Stop() {
    if (!std::exchange(m_running, false)) return;
    if (m_client) {
        m_client->Stop();
        m_client->Reset();
    }
    CancelWaitableTimer(m_timer.get());
    Empty();
}

void Endpoint::Close() {
    m_running = false;
    Disconnect();
    m_format.reset();
}

void Endpoint::Follow() {
    if (!m_format) return;
    Disconnect();
    m_refusal = Connect();
    if (m_running) Run();
}

void Endpoint::Allow(bool allowed) {
    if (std::exchange(m_allowed, allowed) != allowed) Follow();
}

UINT64 Endpoint::Elapsed() const {
    LARGE_INTEGER now{}, second{};
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&second);
    const UINT64 ticks = static_cast<UINT64>(now.QuadPart - m_begin.QuadPart), rate = m_format->rate, hz = static_cast<UINT64>(second.QuadPart);
    return ticks / hz * rate + ticks % hz * rate / hz;
}

}  // namespace WM::Audio
