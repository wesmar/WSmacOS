// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "guest/SocketDevice.h"
#include "support/Text.h"
#include <algorithm>
#include <cstring>
#include <format>

namespace WM::Guest {

#pragma pack(push, 1)
struct SocketDevice::Header {
    UINT64 from, to;
    UINT32 fromPort, toPort, length;
    UINT16 type, operation;
    UINT32 flags, room, consumed;
};
#pragma pack(pop)

namespace {

constexpr UINT16 kKind = 19;
enum : UINT16 { kReceive, kTransmit, kEvents, kQueues };
constexpr UINT64 kHost = 2, kMac = 3;  // the addresses; the first two have a meaning of their own
constexpr UINT16 kStream = 1;
enum Operation : UINT16 { kRequest = 1, kResponse, kReset, kShutdown, kBytes, kCredit, kCreditRequest };
constexpr UINT32 kNoReceive = 1, kNoSend = 2;  // of a shutdown

constexpr UINT32 kRoom = 1u << 18;          // that macOS may send before somebody here reads
constexpr UINT32 kPart = 1u << 16;          // of a stream in one packet
constexpr std::size_t kQueued = 1u << 16;   // that is written and not sent before writable() goes off
constexpr std::uint32_t kFirstPort = 1u << 16;

constexpr Pci::Identity kIdentity = Virtio::Identity(kKind, 0x02, 0x80, 0x08);  // class: network, other

}  // namespace

std::wstring Stream::address() const { return std::format(L"vsock://{}:{}", kHost, m_state->port); }

Stream::~Stream() {
    {
        const auto guard = m_device.work();
        State& state = *m_state;
        state.readable = state.writable = nullptr;
        state.in.clear();
        state.abandoned = state.finish = true;  // what is written still goes
        if (!state.connected) m_device.m_streams.erase(state.port);
    }
    SetEvent(m_device.m_asked.get());
}

std::optional<std::string> Stream::Read() {
    std::string bytes;
    {
        const auto guard = m_device.work();
        State& state = *m_state;
        bytes = std::exchange(state.in, {});
        state.taken += static_cast<std::uint32_t>(bytes.size());
        if (bytes.empty() && (state.ended || state.closed)) return std::nullopt;
        SocketDevice::Signal(state);
        if (state.taken - state.told < kRoom / 2) return bytes;
    }
    SetEvent(m_device.m_asked.get());  // macOS may send again
    return bytes;
}

void Stream::Write(std::string_view bytes) {
    {
        const auto guard = m_device.work();
        if (m_state->closed || m_state->finish) return;
        m_state->out.append(bytes);
        SocketDevice::Signal(*m_state);
    }
    SetEvent(m_device.m_asked.get());
}

void Stream::Finish() {
    {
        const auto guard = m_device.work();
        m_state->finish = true;
    }
    SetEvent(m_device.m_asked.get());
}

SocketDevice::SocketDevice() : VirtioDevice(kIdentity, kQueues) {}

SocketDevice::~SocketDevice() {
    if (m_end) SetEvent(m_end.get());
}

Result<> SocketDevice::Open() {
    m_end.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    m_asked.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    if (!m_end || !m_asked) return Fail(ErrorText(Text::Get(IDS_ERR_DEVICE), GetLastError()));
    m_worker = std::jthread([this] { Work(); });
    return {};
}

Result<std::unique_ptr<Stream>> SocketDevice::Expect() {
    auto state = std::make_shared<State>();
    std::unique_ptr<Stream> stream(new Stream(*this, state));
    stream->m_readable.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    stream->m_writable.reset(CreateEventW(nullptr, TRUE, TRUE, nullptr));
    if (!stream->m_readable || !stream->m_writable) return Fail(ErrorText(Text::Get(IDS_ERR_DEVICE), GetLastError()));
    const auto guard = work();
    state->port = kFirstPort + m_next++ % kFirstPort;
    state->readable = stream->m_readable.get();
    state->writable = stream->m_writable.get();
    m_streams[state->port] = std::move(state);
    return stream;
}

UINT32 SocketDevice::ReadSettings(UINT64 offset) { return offset == 0 ? static_cast<UINT32>(kMac) : 0; }

void SocketDevice::Close(State& state) {
    state.closed = true;
    state.out.clear();
    Signal(state);
}

void SocketDevice::Forget(Streams::iterator stream) {
    Close(*stream->second);
    m_streams.erase(stream);
}

void SocketDevice::Signal(const State& state) {
    if (state.readable) (state.in.empty() && !state.ended && !state.closed ? ResetEvent : SetEvent)(state.readable);
    if (state.writable) (state.out.size() >= kQueued && !state.closed ? ResetEvent : SetEvent)(state.writable);
}

void SocketDevice::Dropped() {
    m_messages.clear();
    for (const auto& [port, state] : m_streams) Close(*state);
    m_streams.clear();
}

void SocketDevice::Work() {
    SetThreadDescription(GetCurrentThread(), L"WSmacOS sockets");
    std::string bytes;
    for (const HANDLE events[]{m_end.get(), m_asked.get()};
         WaitForMultipleObjects(static_cast<DWORD>(std::size(events)), events, FALSE, INFINITE) == WAIT_OBJECT_0 + 1;) {
        const auto guard = work();
        if (!running()) continue;
        bool taken = false;
        for (; const auto chain = queue(kTransmit).Take(memory()); taken = true) {
            Header header{};
            if (Virtio::Read(memory(), chain->request, 0, &header, sizeof header) && header.length <= kRoom) {
                bytes.resize(header.length);
                if (bytes.empty() || Virtio::Read(memory(), chain->request, sizeof header, bytes.data(), header.length)) Take(header, bytes);
            }
            queue(kTransmit).Give(memory(), *chain, 0);
        }
        if (taken || queue(kTransmit).broken()) Announce(kTransmit);
        if (Send()) Announce(kReceive);
    }
}

void SocketDevice::Take(const Header& header, std::string_view bytes) {
    if (header.to != kHost || header.type != kStream) return;
    const auto found = m_streams.find(header.toPort);
    if (found == m_streams.end() ||
        (header.operation == kRequest ? found->second->connected : found->second->peer != header.fromPort || !found->second->connected)) {
        if (header.operation != kReset) Answer(header.toPort, header.fromPort, kReset, nullptr);
        return;
    }
    State& state = *found->second;
    state.room = header.room;
    state.consumed = header.consumed;
    switch (header.operation) {
    case kRequest:
        state.connected = true;
        state.peer = header.fromPort;
        Answer(state.port, state.peer, kResponse, &state);
        break;
    case kBytes:
        if (state.abandoned) state.taken += header.length;
        else if (state.in.size() + bytes.size() <= kRoom) state.in.append(bytes);
        break;
    case kCreditRequest:
        state.told = state.taken;
        Answer(state.port, state.peer, kCredit, &state);
        break;
    case kShutdown:
        if (header.flags & kNoSend) state.ended = true;
        if (header.flags & kNoReceive) {
            state.finish = state.finished = true;
            state.out.clear();
        }
        if (!state.ended || !state.finished) break;
        Answer(state.port, state.peer, kReset, &state);  // both ways are over: this ends the connection
        return Forget(found);
    case kReset: return Forget(found);
    default: break;
    }
    Signal(state);
}

void SocketDevice::Answer(std::uint32_t port, std::uint32_t peer, UINT16 operation, const State* state, UINT32 flags) {
    const Header header{.from = kHost, .to = kMac, .fromPort = port, .toPort = peer, .length = 0, .type = kStream, .operation = operation, .flags = flags,
                        .room = state ? kRoom : 0, .consumed = state ? state->taken : 0};
    m_messages.emplace_back(reinterpret_cast<const char*>(&header), sizeof header);
}

// Hands to macOS what waits for it, as far as it has buffers. True when it did.
bool SocketDevice::Send() {
    bool sent = false;
    // What is to be said that costs none of the credit.
    for (const auto& [port, state] : m_streams) {
        if (!state->connected) continue;
        if (state->taken - state->told >= kRoom / 2) {
            state->told = state->taken;
            Answer(port, state->peer, kCredit, state.get());
        }
        if (state->finish && !state->finished && state->out.empty()) {
            state->finished = true;
            Answer(port, state->peer, kShutdown, state.get(), state->abandoned ? kNoSend | kNoReceive : kNoSend);
        }
    }
    while (!m_messages.empty()) {
        const auto chain = queue(kReceive).Take(memory());
        if (!chain) return sent;
        const std::string& message = m_messages.front();
        const UINT32 size = static_cast<UINT32>(message.size());
        queue(kReceive).Give(memory(), *chain, Virtio::Write(memory(), chain->answer, 0, message.data(), size) ? size : 0);
        m_messages.pop_front();
        sent = true;
    }
    for (const auto& [port, state] : m_streams)
        while (!state->out.empty()) {
            const std::uint32_t credit = state->room - (state->sent - state->consumed);
            if (!state->connected || credit == 0 || credit > state->room) break;
            const auto chain = queue(kReceive).Take(memory());
            if (!chain) return sent;
            const UINT64 space = Virtio::Length(chain->answer);
            UINT32 size = space <= sizeof(Header) ? 0 : static_cast<UINT32>(std::min<UINT64>({state->out.size(), credit, kPart, space - sizeof(Header)}));
            const Header header{
                .from = kHost,
                .to = kMac,
                .fromPort = port,
                .toPort = state->peer,
                .length = size,
                .type = kStream,
                .operation = kBytes,
                .flags = 0,
                .room = kRoom,
                .consumed = state->taken};
            state->told = state->taken;
            const bool written = size && Virtio::Write(memory(), chain->answer, 0, &header, sizeof header) &&
                                 Virtio::Write(memory(), chain->answer, sizeof header, state->out.data(), size);
            queue(kReceive).Give(memory(), *chain, written ? sizeof header + size : 0);
            sent = true;
            if (!written) return sent;
            state->sent += size;
            state->out.erase(0, size);
            Signal(*state);
            if (state->out.empty() && state->finish) SetEvent(m_asked.get());  // the end is still to be said
        }
    return sent;
}

}  // namespace WM::Guest
