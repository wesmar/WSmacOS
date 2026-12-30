// WSmacOS © 2026 Marek Wesołowski - wesmar
// The files of macOS as a drive of Windows. macOS serves them itself: drive.sh runs its own SMB server for as long as the
// drive is there, over the inner network of the machine, which ends at this computer. The password is a new one each time,
// and only this program and that server ever know it.
// Not `wanted`: only cleans up in a macOS that was turned off while the drive was there.
#pragma once
#include "guest/Process.h"
#include "support/Handle.h"
#include <atomic>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>

namespace WM::Bridges {

class Drive {
public:
    Drive(Guest::AgentDevice& agent, Guest::SocketDevice& sockets, bool wanted, LogFn log)
        : m_agent(agent), m_sockets(sockets), m_wanted(wanted), m_log(std::move(log)) {}
    ~Drive();
    Drive(const Drive&) = delete;
    Drive& operator=(const Drive&) = delete;

    Result<> Open();
    // macOS will be asked to turn off, or it was and stays on. The letter goes before, because macOS asks the person first
    // when somebody is connected to its files; returns when that is done.
    void Rest(bool resting);
    // Where a file of macOS is on the drive. Empty: it is not there, or no drive is.
    [[nodiscard]] std::wstring Find(std::wstring_view file) const;

private:
    void Work();
    void Serve();
    [[nodiscard]] Result<Guest::Process> Script() const;
    [[nodiscard]] bool Wait(HANDLE event) const;  // false: it is over

    Guest::AgentDevice& m_agent;
    Guest::SocketDevice& m_sockets;
    const bool m_wanted;
    LogFn m_log;
    KernelHandle m_end, m_turn, m_rested;  // everything ends; `m_resting` has changed; no letter is there
    std::atomic<bool> m_resting = false;
    mutable std::mutex m_lock;      // of the next two
    std::wstring m_letter, m_home;  // the drive, and the folder of macOS that it shows, with its last "/"
    std::jthread m_thread;
};

}  // namespace WM::Bridges
