// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "audio/Microphone.h"
#include <algorithm>
#include <cmath>
#include <span>

namespace WM::Audio {
namespace {

constexpr REFERENCE_TIME kBuffer = 1'000'000;  // 100 ms, for the case that we come late; it adds no delay
constexpr UINT32 kKeptASecond = 5;             // 200 ms wait for macOS at most, older sound is dropped

}  // namespace

Microphone::Microphone() : Endpoint(eCapture, kBuffer) {}

UINT32 Microphone::Ready() {
    if (!open() || !running()) return 0;
    if (m_capture) {
        UINT32 frames = 0;
        HRESULT hr = S_OK;
        while (SUCCEEDED(hr = m_capture->GetNextPacketSize(&frames)) && frames) {
            BYTE* sound = nullptr;
            DWORD flags = 0;
            if (FAILED(hr = m_capture->GetBuffer(&sound, &frames, &flags, nullptr, nullptr))) break;
            Keep(flags & AUDCLNT_BUFFERFLAGS_SILENT ? nullptr : sound, frames);
            m_capture->ReleaseBuffer(frames);
        }
        if (FAILED(hr)) Follow();  // the device is gone or has another format
    }
    if (!m_capture) {
        const UINT64 due = Elapsed();
        Keep(nullptr, due - m_silent);
        m_silent = due;
    }
    return waiting();
}

void Microphone::Take(UINT32 frames) {
    m_sound.erase(m_sound.begin(), m_sound.begin() + std::min<std::size_t>(m_sound.size(), std::size_t{frames} * format().frame()));
}

void Microphone::Keep(const BYTE* sound, UINT64 frames) {
    const UINT32 most = format().rate / kKeptASecond, frame = format().frame();
    if (frames > most) {
        if (sound) sound += (frames - most) * frame;
        frames = most;
    }
    if (const UINT64 all = waiting() + frames; all > most) Take(static_cast<UINT32>(all - most));
    if (!sound) {
        m_sound.resize(m_sound.size() + static_cast<std::size_t>(frames) * frame);
        return;
    }
    m_sound.insert(m_sound.end(), sound, sound + frames * frame);
    const auto values = static_cast<std::size_t>(frames) * format().channels;
    if (format().real) for (const float value : std::span(reinterpret_cast<const float*>(sound), values)) m_loudest = std::max(m_loudest, std::abs(value));
    else for (const INT16 value : std::span(reinterpret_cast<const INT16*>(sound), values)) m_loudest = std::max(m_loudest, std::abs(value / 32768.0f));
}

}  // namespace WM::Audio
