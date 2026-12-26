// WSmacOS © 2026 Marek Wesołowski - wesmar
// Every device of a machine talks to Windows through a channel, and each channel needs a connection with a number that
// the driver of Windows (vmbusr.sys) takes from a list of free ones. A number can stay taken in the hypervisor after a
// machine is long gone. Then the hypervisor refuses the next connection with it, the driver gives the channel up, and
// nobody answers the machine: its firmware or macOS waits, for whatever device it hit, and starts late or not at all.
//
// Only the trace of the driver tells of it, so this listens there. A machine that is started again gets other numbers.
// The bad number itself goes away when Windows is restarted.
#pragma once
#include "support/Common.h"
#include "support/Handle.h"
#include <Windows.h>
#include <evntrace.h>
#include <evntcons.h>
#include <mutex>
#include <thread>

namespace WM::Vmm {

class ChannelWatch {
public:
    explicit ChannelWatch(LogFn log);
    ~ChannelWatch();
    ChannelWatch(const ChannelWatch&) = delete;
    ChannelWatch& operator=(const ChannelWatch&) = delete;

    // The machine that starts now. Forgets what was refused to the one before.
    void Follow(const GUID& machine);
    // Set when Windows refused it a connection.
    [[nodiscard]] HANDLE refused() const noexcept { return m_refused.get(); }

private:
    static void WINAPI OnEvent(EVENT_RECORD* record);
    [[nodiscard]] DWORD Listen();
    void Look(const EVENT_RECORD& record);

    LogFn m_log;
    KernelHandle m_refused;
    std::mutex m_lock;
    GUID m_machine{};
    CONTROLTRACE_ID m_session = 0;
    PROCESSTRACE_HANDLE m_reader = INVALID_PROCESSTRACE_HANDLE;
    std::thread m_thread;
};

}  // namespace WM::Vmm
