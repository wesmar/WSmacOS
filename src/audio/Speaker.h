// WSmacOS © 2026 Marek Wesołowski - wesmar
// The sound output of Windows. Without one the sound is played to nobody.
#pragma once
#include "audio/Endpoint.h"

namespace WM::Audio {

class Speaker final : public Endpoint {
public:
    Speaker();
    ~Speaker() override { Close(); }

    // How many frames may be written now, and how many written ones have not been played.
    [[nodiscard]] UINT32 Room();
    [[nodiscard]] UINT32 waiting() const noexcept { return m_waiting; }
    // The place for the next frames, no more than Room() said; nullptr when nobody hears them.
    [[nodiscard]] BYTE* Begin(UINT32 frames);
    void End(UINT32 frames);

private:
    HRESULT Attach(IAudioClient& client) override;
    void Detach() override { m_render.Reset(); }
    void Empty() override { m_waiting = 0; m_written = 0; }

    Microsoft::WRL::ComPtr<IAudioRenderClient> m_render;
    UINT32 m_size = 0, m_waiting = 0;  // frames
    UINT64 m_written = 0;              // without a device
};

}  // namespace WM::Audio
