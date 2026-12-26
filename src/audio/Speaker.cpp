// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "audio/Speaker.h"
#include <algorithm>

namespace WM::Audio {
namespace {

constexpr REFERENCE_TIME kBuffer = 200'000;  // 20 ms
constexpr UINT32 kBuffersASecond = 50;       // the same without a device

}  // namespace

Speaker::Speaker() : Endpoint(eRender, kBuffer) {}

HRESULT Speaker::Attach(IAudioClient& client) {
    const HRESULT hr = client.GetBufferSize(&m_size);
    return FAILED(hr) ? hr : client.GetService(IID_PPV_ARGS(&m_render));
}

UINT32 Speaker::Room() {
    if (!open()) return 0;
    if (client()) {
        if (SUCCEEDED(client()->GetCurrentPadding(&m_waiting))) return m_size - m_waiting;
        Follow();  // the device is gone or has another format
        if (client()) return m_size;
    }
    if (!running()) return 0;
    const UINT64 played = Elapsed();
    m_written = std::max(m_written, played);
    m_waiting = static_cast<UINT32>(m_written - played);
    return format().rate / kBuffersASecond - std::min(m_waiting, format().rate / kBuffersASecond);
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
