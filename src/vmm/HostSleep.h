// WSmacOS © 2026 Marek Wesołowski - wesmar
// Windows goes to sleep and takes macOS with it. Without a word to the machine its processors stand still in the
// middle of anything, and hours later the clocks of its kernel have jumped: locks and commands count as hung. So the
// machine is paused before Windows sleeps, which stops its clocks as well, and goes on when Windows is back.
#pragma once
#include "support/Common.h"
#include "vmm/Hcs.h"
#include <powrprof.h>
#include <functional>
#include <mutex>

namespace WM::Vmm {

class HostSleep {
public:
    // `awake`: macOS goes on after so many ms, and its time of the day is late. On a thread of Windows, must not take long.
    HostSleep(LogFn log, std::function<void(ULONGLONG slept)> awake);
    ~HostSleep();
    HostSleep(const HostSleep&) = delete;
    HostSleep& operator=(const HostSleep&) = delete;

    // The machine that runs from now on; nullptr: none.
    void Follow(Hcs::System* system);

private:
    static ULONG CALLBACK OnPower(void* context, ULONG type, void* setting);
    void Fall();
    void Wake();

    LogFn m_log;
    std::function<void(ULONGLONG)> m_awake;
    std::mutex m_lock;
    Hcs::System* m_system = nullptr;
    bool m_paused = false;
    ULONGLONG m_since = 0;
    HPOWERNOTIFY m_news = nullptr;
};

}  // namespace WM::Vmm
