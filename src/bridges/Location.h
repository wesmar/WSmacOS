// WSmacOS © 2026 Marek Wesołowski - wesmar
// The position of Windows for macOS, which cannot find its own: location.sh hands it to Apple's own service there. Windows
// is asked only while the person has switched on Location Services in macOS, and macOS itself asks the person for each of
// its programs. The position is written down nowhere here: neither in the log nor in a report.
// Not `wanted`: only takes away what an earlier start left in macOS.
#pragma once
#include "guest/Process.h"
#include "support/Handle.h"
#include <thread>

namespace WM::Bridges {

class Location {
public:
    Location(Guest::AgentDevice& agent, Guest::SocketDevice& sockets, bool wanted, LogFn log)
        : m_agent(agent), m_sockets(sockets), m_wanted(wanted), m_log(std::move(log)) {}
    ~Location();
    Location(const Location&) = delete;
    Location& operator=(const Location&) = delete;

    Result<> Open();

private:
    void Work();
    void Serve();
    [[nodiscard]] bool Wait(HANDLE event) const;  // false: it is over

    Guest::AgentDevice& m_agent;
    Guest::SocketDevice& m_sockets;
    const bool m_wanted;
    LogFn m_log;
    KernelHandle m_end;
    std::jthread m_thread;
};

}  // namespace WM::Bridges
