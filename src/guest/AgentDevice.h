// WSmacOS © 2026 Marek Wesołowski - wesmar
// The line to macOS itself: a virtio console (virtio 1.2, 5.3) with one port, whose name makes macOS
// and its Recovery start Apple's own agent for virtual machines, AppleQEMUGuestAgent, on the other
// end. The agent runs programs as root, turns macOS off and sets its clock; it needs neither a network
// nor a user who is logged in. Its protocol is that of the QEMU guest agent: a JSON document a line.
#pragma once
#include "support/Common.h"
#include "support/Handle.h"
#include "support/Json.h"
#include "virtio/VirtioDevice.h"
#include <deque>
#include <mutex>
#include <string>
#include <thread>

namespace WM::Guest {

class AgentDevice final : public Virtio::VirtioDevice {
public:
    AgentDevice();
    ~AgentDevice() override;

    Result<> Open();

    // Signaled as long as the agent listens. A restart of macOS ends that and begins it anew.
    [[nodiscard]] HANDLE listening() const noexcept { return m_listening.get(); }
    [[nodiscard]] HANDLE silent() const noexcept { return m_silent.get(); }  // the opposite
    // One command of the protocol and the value it returns. Waits for the answer; fails when the agent
    // stops listening or the program ends first, and for a command of more than kLongest bytes.
    static constexpr std::size_t kLongest = 960;
    Result<Json::Value> Ask(std::wstring_view command, Json::Object arguments);

private:
    UINT32 ReadSettings(UINT64 offset) override;
    HANDLE Bell(UINT16) const override { return m_asked.get(); }
    void Dropped() override;

    void Work();
    // With the lock of work() held:
    void Obey(std::span<const BYTE> message);
    void Greet();
    void Listens(bool on);
    void Hear(std::string_view bytes);
    void Tell(UINT16 event, std::string_view more = {});
    bool Drain(UINT16 index, const std::function<void(std::span<const BYTE>)>& take);
    bool Fill(UINT16 index, std::string& bytes);

    KernelHandle m_end, m_asked, m_listening, m_silent, m_answered;
    std::mutex m_one;  // command at a time
    std::deque<std::string> m_messages;  // for the driver
    std::string m_out, m_in;             // for the agent, and the line that comes from it
    std::string m_answer;
    UINT64 m_greetings = 0;    // sent so far; the agent returns their numbers
    bool m_greeting = false;   // the agent is there, but has not answered yet
    bool m_heard = false;      // it did, but not yet the last one
    std::jthread m_worker;
};

}  // namespace WM::Guest
