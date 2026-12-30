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

constexpr UINT16 kKind = 25, kControl = 0, kTransmit = 2, kReceive = 3, kQueues = 4;  // 1 is for events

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
struct Moved {
    UINT32 status, waiting;
};

constexpr BYTE kInt16 = 5, kFloat = 19, k44100 = 6, k48000 = 7, kOutput = 0, kInput = 1, kFrontLeft = 3, kFrontRight = 4;

constexpr StreamInfo Stream(BYTE direction) {
    return {.node = 0, .features = 0, .formats = 1ull << kInt16 | 1ull << kFloat, .rates = 1ull << k44100 | 1ull << k48000,
            .direction = direction, .fewestChannels = 1, .mostChannels = 2, .padding = {}};
}
constexpr ChannelInfo Channels(BYTE direction) { return {.node = 0, .direction = direction, .channels = 2, .positions = {kFrontLeft, kFrontRight}}; }

// class: multimedia, audio
constexpr Pci::Identity kPlayer = Virtio::Identity(kKind, 0x04, 0x01, 0x05), kRecorder = Virtio::Identity(kKind, 0x04, 0x01, 0x0b, 0x1b00);

constexpr UINT32 kHeader = 4;  // of a buffer: the number of the stream

}  // namespace

SoundDevice::SoundDevice(Direction direction) : VirtioDevice(direction == Direction::Records ? kRecorder : kPlayer, kQueues), m_direction(direction) {}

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

void SoundDevice::Allow(bool allowed) {
    m_allowed = allowed;
    if (m_asked) SetEvent(m_asked.get());
}

UINT16 SoundDevice::line() const noexcept { return records() ? kReceive : kTransmit; }

UINT32 SoundDevice::ReadSettings(UINT64 offset) {
    constexpr UINT32 kSettings[]{0, 1, 1};  // jacks, streams, channel maps
    return offset / 4 < std::size(kSettings) ? kSettings[offset / 4] : 0;
}

HANDLE SoundDevice::Bell(UINT16 queue) const { return queue == kControl ? m_asked.get() : queue == line() ? m_filled.get() : nullptr; }

void SoundDevice::Dropped() {
    m_buffers.clear();
    m_format.reset();
    m_moving = false;
    if (m_asked) SetEvent(m_asked.get());  // the worker closes the device of Windows
}

void SoundDevice::Work() {
    const HRESULT apartment = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    DWORD task = 0;
    const HANDLE priority = AvSetMmThreadCharacteristicsW(L"Audio", &task);
    m_endpoint = records() ? static_cast<Endpoint*>(&m_microphone.emplace()) : &m_speaker.emplace();
    for (const HANDLE events[]{m_end.get(), m_asked.get(), m_filled.get(), m_endpoint->changed(), m_endpoint->clock(), m_endpoint->timer()};;) {
        const DWORD event = WaitForMultipleObjects(static_cast<DWORD>(std::size(events)), events, FALSE, INFINITE);
        if (event == WAIT_OBJECT_0 || event == WAIT_FAILED) break;
        const auto guard = work();
        m_endpoint->Allow(m_allowed);
        if (event == WAIT_OBJECT_0 + 3) m_endpoint->Follow();
        Answer();
        Collect();
        Move();
        if (!m_format && m_endpoint->open()) m_endpoint->Close();
    }
    m_endpoint = nullptr;
    m_speaker.reset();
    m_microphone.reset();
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
    case kStreamInfo: return inform(Stream(records() ? kInput : kOutput));
    case kChannelInfo: return inform(Channels(records() ? kInput : kOutput));
    case kSetParameters: case kPrepare: case kRelease: case kStart: case kStop: break;
    default: return kNotSupported;
    }
    if (request[1] != 0) return kBadMessage;
    if (request[0] == kSetParameters) return SetParameters(chain);
    if (!m_format) return kBadMessage;
    switch (request[0]) {
    case kPrepare: m_endpoint->Open(*m_format); break;
    case kStart:
        m_moving = true;
        Collect();
        Move();  // the buffer of Windows is full when it starts to play
        m_endpoint->Start();
        if (!m_log) break;
        m_log(
            std::format(
                L"{}: {} Hz, {} channels, {} bits{}", records() ? L"Microphone" : L"Sound", m_format->rate, m_format->channels, m_format->bits,
                m_endpoint->connected() ? L""
                : !m_allowed            ? L"; turned off"
                                        : std::format(L"; Windows gives no device (0x{:08X})", static_cast<unsigned long>(m_endpoint->refusal()))));
        if (records() && m_endpoint->refusal() == E_ACCESSDENIED) m_log(Text::Get(IDS_LOG_MICROPHONE_BLOCKED));
        break;
    case kStop:
        m_moving = false;
        m_endpoint->Stop();
        if (records() && m_log) m_log(std::format(L"Microphone: macOS has finished, the loudest value was {:.4f} of 1", m_microphone->Loudest()));
        break;
    default:  // release: every buffer goes back before the answer
        Collect();
        m_moving = false;
        for (const Buffer& buffer : m_buffers) GiveBack(buffer, kOk);
        if (!m_buffers.empty()) Announce(line());
        m_buffers.clear();
        m_endpoint->Close();
    }
    return kOk;
}

UINT32 SoundDevice::SetParameters(const Virtio::Chain& chain) {
    Parameters wanted{};
    if (!Virtio::Read(memory(), chain.request, 0, &wanted, sizeof wanted)) return kBadMessage;
    if (wanted.features || (wanted.format != kInt16 && wanted.format != kFloat) || (wanted.rate != k44100 && wanted.rate != k48000) || wanted.channels < 1 ||
        wanted.channels > 2)
        return kNotSupported;
    m_format = Format{
        .rate = wanted.rate == k48000 ? 48000u : 44100u,
        .channels = wanted.channels,
        .bits = static_cast<UINT16>(wanted.format == kFloat ? 32 : 16),
        .real = wanted.format == kFloat};
    return kOk;
}

void SoundDevice::Collect() {
    // A buffer to play: its header, then the sound. One to fill: the sound, then the result.
    const UINT32 besides = records() ? sizeof(Moved) : kHeader;
    while (running()) {
        auto chain = queue(line()).Take(memory());
        if (!chain) break;
        const UINT64 length = Virtio::Length(records() ? chain->answer : chain->request);
        m_buffers.push_back({std::move(*chain), static_cast<UINT32>(std::clamp<UINT64>(length, besides, UINT32_MAX) - besides)});
    }
    if (queue(line()).broken()) Announce(line());
}

void SoundDevice::Move() {
    if (!m_moving || !m_format || !m_endpoint->open()) return;
    const UINT32 frame = m_format->frame();
    bool given = false;
    for (UINT32 left = records() ? m_microphone->Ready() : m_speaker->Room(); !m_buffers.empty();) {
        Buffer& buffer = m_buffers.front();
        if (const UINT32 frames = std::min(left, (buffer.bytes - buffer.done) / frame)) {
            if (records()) Record(buffer, frames);
            else Play(buffer, frames);
            buffer.done += frames * frame;
            left -= frames;
            m_moved += frames;
        }
        if (buffer.bytes - buffer.done >= frame) break;  // the rest waits for Windows
        GiveBack(buffer, kOk);
        m_buffers.pop_front();
        given = true;
    }
    if (given) Announce(line());
}

void SoundDevice::Play(const Buffer& buffer, UINT32 frames) {
    const UINT32 bytes = frames * m_format->frame();
    BYTE* const place = m_speaker->Begin(frames);
    if (place && !Virtio::Read(memory(), buffer.chain.request, kHeader + buffer.done, place, bytes)) std::memset(place, 0, bytes);
    m_speaker->End(frames);
}

void SoundDevice::Record(const Buffer& buffer, UINT32 frames) {
    (void)Virtio::Write(memory(), buffer.chain.answer, buffer.done, m_microphone->sound(), frames * m_format->frame());
    m_microphone->Take(frames);
}

void SoundDevice::GiveBack(const Buffer& buffer, UINT32 status) {
    const UINT32 waiting = records() ? m_microphone->waiting() : m_speaker->waiting();
    const Moved moved{status, m_format ? waiting * m_format->frame() : 0};
    const bool told = Virtio::Write(memory(), buffer.chain.answer, records() ? buffer.bytes : 0, &moved, sizeof moved);
    queue(line()).Give(memory(), buffer.chain, told ? (records() ? buffer.done : 0) + sizeof moved : 0);
}

}  // namespace WM::Audio
