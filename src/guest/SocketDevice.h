// WSmacOS © 2026 Marek Wesołowski - wesmar
// Streams between programs in macOS and this one, without a network: a virtio socket device (virtio
// 1.2, 5.10). macOS knows such sockets as AF_VSOCK, its driver is Apple's own, AppleVirtIOSocket.
// Every stream begins in macOS, with a connection to a port that waits here for just that one.
#pragma once
#include "support/Common.h"
#include "support/Handle.h"
#include "virtio/VirtioDevice.h"
#include <deque>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <thread>

namespace WM::Guest {

class SocketDevice;

// One connection. Its owner lets go of it before the device ends.
class Stream {
public:
    ~Stream();
    Stream(const Stream&) = delete;
    Stream& operator=(const Stream&) = delete;

    // What a program in macOS connects to, as Apple's agent takes it.
    [[nodiscard]] std::wstring address() const;

    // Signaled when Read has something to say: bytes, or that there will be no more.
    [[nodiscard]] HANDLE readable() const noexcept { return m_readable.get(); }
    // The bytes that are there, without waiting. Nullopt: none, and none will come.
    std::optional<std::string> Read();

    // Signaled when Write would not make a long queue longer.
    [[nodiscard]] HANDLE writable() const noexcept { return m_writable.get(); }
    void Write(std::string_view bytes);
    // Nothing more will be written; macOS reads the end of the file.
    void Finish();

private:
    friend class SocketDevice;
    struct State {  // under the lock of the device
        std::uint32_t port = 0, peer = 0;
        std::string in, out;
        std::uint32_t taken = 0, told = 0;               // bytes that left `in`, and what macOS knows of that
        std::uint32_t sent = 0, room = 0, consumed = 0;  // bytes for macOS, and how many it takes in all
        bool connected = false, ended = false, closed = false;  // ended: macOS sends no more
        bool finish = false, finished = false, abandoned = false;
        HANDLE readable = nullptr, writable = nullptr;
    };

    Stream(SocketDevice& device, std::shared_ptr<State> state) : m_device(device), m_state(std::move(state)) {}

    SocketDevice& m_device;
    std::shared_ptr<State> m_state;
    KernelHandle m_readable, m_writable;
};

class SocketDevice final : public Virtio::VirtioDevice {
public:
    SocketDevice();
    ~SocketDevice() override;

    Result<> Open();
    // A stream that waits for its connection.
    Result<std::unique_ptr<Stream>> Expect();

private:
    friend class Stream;
    using State = Stream::State;
    using Streams = std::map<std::uint32_t, std::shared_ptr<State>>;  // by the port here
    struct Header;

    UINT32 ReadSettings(UINT64 offset) override;
    HANDLE Bell(UINT16) const override { return m_asked.get(); }
    void Dropped() override;

    void Work();
    // With the lock of work() held:
    void Take(const Header& header, std::string_view bytes);
    bool Send();
    void Answer(std::uint32_t port, std::uint32_t peer, UINT16 operation, const State* state, UINT32 flags = 0);
    static void Close(State& state);
    void Forget(Streams::iterator stream);
    static void Signal(const State& state);

    KernelHandle m_end, m_asked;
    Streams m_streams;
    std::deque<std::string> m_messages;  // for macOS, without bytes of a stream
    std::uint32_t m_next = 0;
    std::jthread m_worker;
};

}  // namespace WM::Guest
