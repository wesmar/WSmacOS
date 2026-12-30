// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "usb/Camera.h"
#include <algorithm>
#include <cstring>

namespace WM::Usb {
namespace {

constexpr BYTE kPipe = 0x81, kStreaming = 1;  // the endpoint of the pictures; the number of their interface
constexpr BYTE kEye = 1, kUnit = 2, kExit = 3;  // the parts of the camera
constexpr UINT32 kClock = 10'000'000;
constexpr UINT32 kHeader = 12;  // before each picture

enum Request : BYTE { kSetCurrent = 0x01, kGetCurrent = 0x81, kGetLeast, kGetMost, kGetStep, kGetLength, kGetInfo, kGetUsual };
enum Control : BYTE { kProbe = 1, kCommit = 2 };

// The bits of a header: which of two pictures in turn, the end of the picture, a time stamp, the end of the header.
constexpr BYTE kLast = 0x02, kStamp = 0x04, kNoMore = 0x80;

void AppendFormat(std::vector<BYTE>& to, BYTE index, std::span<const Mode* const> modes) {
    constexpr int kUncompressed = 4, kCompressed = 6;
    const Mode::Format format = modes.front()->format;
    const bool compressed = format == Mode::Format::Mjpeg;
    const BYTE frames = static_cast<BYTE>(modes.size());
    if (compressed) {
        Append(to, {11, 0x24, kCompressed, index, frames, 1, 1, 0, 0, 0, 0});
    } else {
        Append(to, {27, 0x24, kUncompressed, index, frames});
        if (format == Mode::Format::Nv12) Append(to, {'N', 'V', '1', '2'});
        else Append(to, {'Y', 'U', 'Y', '2'});
        Append(to, {0x00, 0x00, 0x10, 0x00, 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71, format == Mode::Format::Nv12 ? 12 : 16, 1, 0, 0, 0, 0});
    }
    BYTE number = 0;
    for (const Mode* mode : modes) {
        const UINT32 bits = mode->bytes() * 8;
        const auto rate = [&](UINT32 interval) {
            return static_cast<UINT32>(std::min<std::uint64_t>(static_cast<std::uint64_t>(bits) * kClock / interval, 0xFFFF'FFFF));
        };
        Append(to, {static_cast<int>(26 + 4 * mode->intervals.size()), 0x24, (compressed ? kCompressed : kUncompressed) + 1, ++number, 0});
        AppendNumber(to, mode->width);
        AppendNumber(to, mode->height);
        AppendNumber(to, rate(mode->intervals.back()));
        AppendNumber(to, rate(mode->intervals.front()));
        AppendNumber(to, mode->bytes());
        AppendNumber(to, mode->intervals.front());
        Append(to, {static_cast<int>(mode->intervals.size())});
        for (const UINT32 interval : mode->intervals) AppendNumber(to, interval);
    }
    Append(to, {6, 0x24, 13, 1, 1, 4});  // colours: BT.709, with the matrix of BT.601, as almost every camera
}

}  // namespace

Camera::Camera(std::unique_ptr<Lens> lens) : m_lens(std::move(lens)) {
    for (const Mode::Format format : {Mode::Format::Nv12, Mode::Format::Yuy2, Mode::Format::Mjpeg}) {
        std::vector<const Mode*> modes;
        for (const Mode& mode : m_lens->modes())
            if (mode.format == format) modes.push_back(&mode);
        if (!modes.empty()) m_formats.push_back(std::move(modes));
    }
    std::vector<BYTE> formats;
    for (std::size_t i = 0; i < m_formats.size(); ++i) AppendFormat(formats, static_cast<BYTE>(i + 1), m_formats[i]);

    std::vector<BYTE> all;
    Append(all, {8, 11, 0, 2, 0x0E, 3, 0, 0});     // the two interfaces belong together: video
    Append(all, {9, 4, 0, 0, 0, 0x0E, 1, 0, 0});  // control
    std::vector<BYTE> parts;
    Append(parts, {18, 0x24, 2, kEye, 0x01, 0x02, 0, 0, 0, 0, 0, 0, 0, 0, 3, 0, 0, 0});  // a camera without zoom and focus
    Append(parts, {12, 0x24, 5, kUnit, kEye, 0, 0, 2, 0, 0, 0, 0});                        // nothing to adjust
    Append(parts, {9, 0x24, 3, kExit, 0x01, 0x01, 0, kUnit, 0});
    Append(all, {13, 0x24, 1, 0x10, 0x01});
    AppendNumber(all, static_cast<UINT16>(13 + parts.size()));
    AppendNumber(all, kClock);
    Append(all, {1, kStreaming});
    all.append_range(parts);

    const BYTE header = static_cast<BYTE>(13 + m_formats.size());
    Append(all, {9, 4, kStreaming, 0, 1, 0x0E, 2, 0, 0});  // pictures
    Append(all, {header, 0x24, 1, static_cast<int>(m_formats.size())});
    AppendNumber(all, static_cast<UINT16>(header + formats.size()));
    Append(all, {kPipe, 0, kExit, 0, 0, 0, 1});
    all.insert(all.end(), m_formats.size(), 0);
    all.append_range(formats);
    Append(all, {7, 5, kPipe, 2, 0x00, 0x04, 0});  // bulk, packets of 1024 bytes
    Append(all, {6, 0x30, 15, 0, 0, 0});
    Describe({.vendor = 0x1209, .product = 0x0001, .kind = {0xEF, 0x02, 0x01}, .configuration = std::move(all), .interfaces = 2, .name = m_lens->name()});
    m_probe = m_commit = Settled({});
}

Camera::~Camera() { m_lens->Close(); }

const Mode& Camera::ModeOf(const Wish& wish) const { return *m_formats[wish.format - 1u][wish.frame - 1u]; }

// The nearest that the camera can do.
Camera::Wish Camera::Settled(Wish wish) const {
    if (wish.format == 0 || wish.format > m_formats.size()) wish.format = 1;
    if (wish.frame == 0 || wish.frame > m_formats[wish.format - 1u].size()) wish.frame = 1;
    const Mode& mode = ModeOf(wish);
    const auto interval = std::ranges::find_if(mode.intervals, [&](UINT32 one) { return one >= wish.interval; });
    wish.interval = interval == mode.intervals.end() ? mode.intervals.back() : *interval;
    wish.keyFrames = wish.pFrames = wish.quality = wish.window = 0;
    wish.delay = 0;
    wish.pictureBytes = mode.bytes();
    wish.payloadBytes = mode.bytes() + kHeader;  // a picture goes in one piece
    wish.clock = kClock;
    wish.framing = 3;  // the header tells the pictures apart, and where one ends
    wish.preferred = wish.oldest = wish.newest = 1;
    return wish;
}

bool Camera::Answer(const Setup& setup, std::vector<BYTE>& data) {
    const BYTE control = static_cast<BYTE>(setup.value >> 8);
    if (setup.index != kStreaming || (control != kProbe && control != kCommit)) return false;  // the parts of the camera have no controls
    Wish& wish = control == kProbe ? m_probe : m_commit;
    const auto give = [&](const Wish& what) {
        data.assign(reinterpret_cast<const BYTE*>(&what), reinterpret_cast<const BYTE*>(&what) + sizeof what);
        return true;
    };
    switch (setup.request) {
    case kSetCurrent: {
        Wish wanted{};  // a version 1.0 has only the first 26 bytes
        std::memcpy(&wanted, data.data(), std::min(data.size(), sizeof wanted));
        wish = Settled(wanted);
        return true;
    }
    case kGetCurrent: return give(wish);
    case kGetLeast: case kGetMost: case kGetUsual: return give(Settled({.hint = 0, .format = m_probe.format, .frame = m_probe.frame}));
    case kGetLength: data = {sizeof(Wish), 0}; return true;
    case kGetInfo: data = {3}; return true;  // it can be read and set
    default: return false;
    }
}

void Camera::Reset() {
    Abort(kPipe);
    m_probe = m_commit = Settled({});
    Gadget::Reset();
}

void Camera::Move(std::shared_ptr<const Transfer> transfer) {
    if (transfer->endpoint != kPipe) return transfer->Finish(End::Stalled, 0);
    {
        const std::scoped_lock guard(m_lock);
        m_waiting.push_back(std::move(transfer));
        Send();
    }
    if (!std::exchange(m_open, true)) m_lens->Open(ModeOf(m_commit), m_commit.interval, [this](std::span<const BYTE> picture) { Picture(picture); });
}

void Camera::Abort(BYTE endpoint) {
    if (endpoint != kPipe) return;
    {
        const std::scoped_lock guard(m_lock);
        m_waiting.clear();
        m_payload.clear();
        m_sent = 0;
    }
    if (std::exchange(m_open, false)) m_lens->Close();
}

// A picture that comes while the one before still goes out is left out.
void Camera::Picture(std::span<const BYTE> picture) {
    const std::scoped_lock guard(m_lock);
    if (m_sent < m_payload.size() || m_waiting.empty()) return;
    LARGE_INTEGER now{}, second{};
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&second);
    const UINT32 stamp = static_cast<UINT32>(static_cast<double>(now.QuadPart) / static_cast<double>(second.QuadPart) * kClock);
    m_payload.assign({static_cast<BYTE>(kHeader), static_cast<BYTE>(m_toggle | kLast | kStamp | kNoMore)});
    AppendNumber(m_payload, stamp);
    m_payload.resize(kHeader);
    m_payload.append_range(picture);
    m_toggle ^= 1;
    m_sent = 0;
    Send();
}

void Camera::Send() {
    while (m_sent < m_payload.size() && !m_waiting.empty()) {
        const auto transfer = std::move(m_waiting.front());
        m_waiting.pop_front();
        const UINT32 part = static_cast<UINT32>(std::min<std::size_t>(transfer->length, m_payload.size() - m_sent));
        const bool written = transfer->Write(0, m_payload.data() + m_sent, part);
        m_sent += part;
        transfer->Finish(written ? End::Good : End::Broken, written ? part : 0);
    }
}

}  // namespace WM::Usb
