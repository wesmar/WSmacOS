// WSmacOS © 2026 Marek Wesołowski - wesmar
// The sound input of Windows. Without one, or without permission, there is silence.
#pragma once
#include "audio/Endpoint.h"
#include <utility>
#include <vector>

namespace WM::Audio {

class Microphone final : public Endpoint {
public:
    Microphone();
    ~Microphone() override { Close(); }

    // Fetches what has been recorded; how many frames wait at sound(), the oldest first.
    [[nodiscard]] UINT32 Ready();
    [[nodiscard]] UINT32 waiting() const noexcept { return open() ? static_cast<UINT32>(m_sound.size() / format().frame()) : 0; }
    [[nodiscard]] const BYTE* sound() const noexcept { return m_sound.data(); }
    void Take(UINT32 frames);
    // The loudest value since the last question, of 1: whether Windows records anything at all.
    [[nodiscard]] float Loudest() { return std::exchange(m_loudest, 0.0f); }

private:
    HRESULT Attach(IAudioClient& client) override { return client.GetService(IID_PPV_ARGS(&m_capture)); }
    void Detach() override { m_capture.Reset(); }
    void Empty() override { m_sound.clear(); m_silent = 0; }
    void Keep(const BYTE* sound, UINT64 frames);  // nullptr: silence

    Microsoft::WRL::ComPtr<IAudioCaptureClient> m_capture;
    std::vector<BYTE> m_sound;
    UINT64 m_silent = 0;  // frames of silence so far, without a device
    float m_loudest = 0;
};

}  // namespace WM::Audio
