// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "audio/SoundDevice.h"
#include "support/Text.h"
#include <avrt.h>
#include <objbase.h>
#include <algorithm>
#include <cstring>
#include <format>

#pragma comment(lib, "avrt.lib")

namespace WM::Audio {
namespace {

constexpr UINT16 kKind = 25, kControl = 0, kTransmit = 2, kQueues = 4;  // 1 is for events, 3 for a microphone

enum Request : UINT32 { kJackInfo = 1, kStreamInfo = 0x0100, kSetParameters, kPrepare, kRelease, kStart, kStop, kChannelInfo = 0x0200 };
enum Status : UINT32 { kOk = 0x8000, kBadMessage, kNotSupported, kFailed };

struct Query {
    UINT32 code, first, count, size;
};
struct StreamInfo {
    UINT32 node, features;
    UINT64 formats, rates;
    BYTE direction, fewestChannels, mostChannels, padding[5];
};
static_assert(sizeof(StreamInfo) == 32);
struct ChannelInfo {
    UINT32 node;
    BYTE direction, channels, positions[18];
};
static_assert(sizeof(ChannelInfo) == 24);
struct Parameters {
    UINT32 code, stream, bufferBytes, periodBytes, features;
    BYTE channels, format, rate, padding;
};
static_assert(sizeof(Parameters) == 24);
struct Played {
    UINT32 status, waiting;
};

constexpr BYTE kInt16 = 5, kFloat = 19, k44100 = 6, k48000 = 7, kOutput = 0, kFrontLeft = 3, kFrontRight = 4;

constexpr StreamInfo kStream{.node = 0, .features = 0, .formats = 1ull << kInt16 | 1ull << kFloat, .rates = 1ull << k44100 | 1ull << k48000,
                             .direction = kOutput, .fewestChannels = 1, .mostChannels = 2, .padding = {}};
constexpr ChannelInfo kChannels{.node = 0, .direction = kOutput, .channels = 2, .positions = {kFrontLeft, kFrontRight}};

constexpr Pci::Identity kIdentity = Virtio::Identity(kKind, 0x04, 0x01, 0x05);  // class: multimedia, audio

constexpr UINT32 kHeader = 4;  // of a buffer: the number of the stream

}  // namespace

SoundDevice::SoundDevice() : VirtioDevice(kIdentity, kQueues) {}

SoundDevice::~SoundDevice() {
    if (m_end) SetEvent(m_end.get());
}

Result<> SoundDevice::Open(LogFn log) {
    m_log = std::move(log);
    m_end.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    m_asked.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    m_filled.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    if (!m_end || !m_asked || !m_filled) return Fail(ErrorText(Text::Get(IDS_ERR_DEVICE), GetLastError()));
    m_worker = std::jthread([this] { Work(); });
    return {};
}

UINT32 SoundDevice::ReadSettings(UINT64 offset) {
    constexpr UINT32 kSettings[]{0, 1, 1};  // jacks, streams, channel maps
    return offset / 4 < std::size(kSettings) ? kSettings[offset / 4] : 0;
}

HANDLE SoundDevice::Bell(UINT16 queue) const { return queue == kControl ? m_asked.get() : queue == kTransmit ? m_filled.get() : nullptr; }

void SoundDevice::Dropped() {
    m_buffers.clear();
    m_format.reset();
    m_playing = false;
    if (m_asked) SetEvent(m_asked.get());  // the worker closes the speaker
}

void SoundDevice::Work() {
    const HRESULT apartment = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    DWORD task = 0;
    const HANDLE priority = AvSetMmThreadCharacteristicsW(L"Audio", &task);
    m_speaker.emplace();
    for (const HANDLE events[]{m_end.get(), m_asked.get(), m_filled.get(), m_speaker->changed(), m_speaker->clock(), m_speaker->timer()};;) {
        const DWORD event = WaitForMultipleObjects(static_cast<DWORD>(std::size(events)), events, FALSE, INFINITE);
        if (event == WAIT_OBJECT_0 || event == WAIT_FAILED) break;
        const auto guard = work();
        if (event == WAIT_OBJECT_0 + 3) m_speaker->Follow();
        Answer();
        Collect();
        Play();
        if (!m_format && m_speaker->open()) m_speaker->Close();
    }
    m_speaker.reset();
    if (priority) AvRevertMmThreadCharacteristics(priority);
    if (SUCCEEDED(apartment)) CoUninitialize();
}

void SoundDevice::Answer() {
    bool given = false;
    while (running()) {
        const auto chain = queue(kControl).Take(memory());
        if (!chain) break;
        UINT32 written = sizeof(UINT32);
        const UINT32 status = Obey(*chain, written);
        if (!Virtio::Write(memory(), chain->answer, 0, &status, sizeof status)) written = 0;
        queue(kControl).Give(memory(), *chain, written);
        given = true;
    }
    if (given || queue(kControl).broken()) Announce(kControl);
}

UINT32 SoundDevice::Obey(const Virtio::Chain& chain, UINT32& written) {
    UINT32 request[2]{};  // what is asked, and of which stream or from which one on
    if (!Virtio::Read(memory(), chain.request, 0, request, sizeof request)) return kBadMessage;

    const auto inform = [&](const auto& info) -> UINT32 {
        Query query{};
        if (!Virtio::Read(memory(), chain.request, 0, &query, sizeof query)) return kBadMessage;
        if (query.count == 0) return kOk;
        if (query.first != 0 || query.count != 1 || query.size != sizeof info ||
            !Virtio::Write(memory(), chain.answer, written, &info, sizeof info))
            return kBadMessage;
        written += sizeof info;
        return kOk;
    };
    switch (request[0]) {
    case kJackInfo: return kOk;  // there are none to describe
    case kStreamInfo: return inform(kStream);
    case kChannelInfo: return inform(kChannels);
    case kSetParameters: case kPrepare: case kRelease: case kStart: case kStop: break;
    default: return kNotSupported;
    }
    if (request[1] != 0) return kBadMessage;
    if (request[0] == kSetParameters) return SetParameters(chain);
    if (!m_format) return kBadMessage;
    switch (request[0]) {
    case kPrepare: m_speaker->Open(*m_format); break;
    case kStart:
        m_playing = true;
        Collect();
        Play();  // the buffer of Windows is full when it starts
        m_speaker->Start();
        if (m_log)
            m_log(std::format(L"Sound: {} Hz, {} channels, {} bits{}", m_format->rate, m_format->channels, m_format->bits,
                              m_speaker->heard() ? L"" : L"; Windows has no sound output"));
        break;
    case kStop:
        m_playing = false;
        m_speaker->Stop();
        break;
    default:  // release: every buffer goes back before the answer
        Collect();
        m_playing = false;
        for (const Buffer& buffer : m_buffers) GiveBack(buffer, kOk);
        if (!m_buffers.empty()) Announce(kTransmit);
        m_buffers.clear();
        m_speaker->Close();
    }
    return kOk;
}

UINT32 SoundDevice::SetParameters(const Virtio::Chain& chain) {
    Parameters wanted{};
    if (!Virtio::Read(memory(), chain.request, 0, &wanted, sizeof wanted)) return kBadMessage;
    if (wanted.features || (wanted.format != kInt16 && wanted.format != kFloat) || (wanted.rate != k44100 && wanted.rate != k48000) || wanted.channels < 1 ||
        wanted.channels > 2)
        return kNotSupported;
    m_format = Format{.rate = wanted.rate == k48000 ? 48000u : 44100u, .channels = wanted.channels, .bits = static_cast<UINT16>(wanted.format == kFloat ? 32 : 16),
                      .real = wanted.format == kFloat};
    return kOk;
}

void SoundDevice::Collect() {
    while (running()) {
        auto chain = queue(kTransmit).Take(memory());
        if (!chain) break;
        const UINT64 length = Virtio::Length(chain->request);
        m_buffers.push_back({std::move(*chain), static_cast<UINT32>(std::clamp<UINT64>(length, kHeader, UINT32_MAX) - kHeader)});
    }
    if (queue(kTransmit).broken()) Announce(kTransmit);
}

void SoundDevice::Play() {
    if (!m_playing || !m_format || !m_speaker->open()) return;
    const UINT32 frame = m_format->frame();
    bool given = false;
    for (UINT32 room = m_speaker->Room(); !m_buffers.empty();) {
        Buffer& buffer = m_buffers.front();
        const UINT32 frames = std::min(room, (buffer.bytes - buffer.done) / frame);
        if (frames) {
            BYTE* const place = m_speaker->Begin(frames);
            if (place && !Virtio::Read(memory(), buffer.chain.request, kHeader + buffer.done, place, frames * frame)) std::memset(place, 0, frames * frame);
            m_speaker->End(frames);
            buffer.done += frames * frame;
            room -= frames;
            m_played += frames;
        }
        if (buffer.bytes - buffer.done >= frame) break;  // the rest waits for room
        GiveBack(buffer, kOk);
        m_buffers.pop_front();
        given = true;
    }
    if (given) Announce(kTransmit);
}

void SoundDevice::GiveBack(const Buffer& buffer, UINT32 status) {
    const Played played{status, m_format ? m_speaker->waiting() * m_format->frame() : 0};
    const bool told = Virtio::Write(memory(), buffer.chain.answer, 0, &played, sizeof played);
    queue(kTransmit).Give(memory(), buffer.chain, told ? sizeof played : 0);
}

}  // namespace WM::Audio
