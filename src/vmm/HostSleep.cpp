// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "vmm/HostSleep.h"
#include <format>
#include <utility>

#pragma comment(lib, "powrprof.lib")

namespace WM::Vmm {

HostSleep::HostSleep(LogFn log, std::function<void(ULONGLONG)> awake) : m_log(std::move(log)), m_awake(std::move(awake)) {
    DEVICE_NOTIFY_SUBSCRIBE_PARAMETERS where{OnPower, this};
    if (const DWORD error = PowerRegisterSuspendResumeNotification(DEVICE_NOTIFY_CALLBACK, &where, &m_news); error != ERROR_SUCCESS) {
        m_news = nullptr;
        m_log(std::format(L"sleep: Windows does not tell of it ({})", error));
    }
}

HostSleep::~HostSleep() {
    if (m_news) PowerUnregisterSuspendResumeNotification(m_news);
}

void HostSleep::Follow(Hcs::System* system) {
    const std::scoped_lock guard(m_lock);
    m_system = system;
    m_paused = false;
}

ULONG CALLBACK HostSleep::OnPower(void* context, ULONG type, void*) {
    auto& self = *static_cast<HostSleep*>(context);
    if (type == PBT_APMSUSPEND) self.Fall();
    if (type == PBT_APMRESUMEAUTOMATIC || type == PBT_APMRESUMESUSPEND) self.Wake();  // the second follows the first when somebody is there
    return ERROR_SUCCESS;
}

void HostSleep::Fall() {
    const std::scoped_lock guard(m_lock);
    if (!m_system || m_paused) return;
    m_since = GetTickCount64();
    const auto paused = m_system->Pause();
    m_paused = paused.has_value();
    m_log(m_paused ? std::format(L"sleep: Windows goes to sleep, macOS waits ({} ms)", GetTickCount64() - m_since) : L"sleep: " + paused.error());
}

void HostSleep::Wake() {
    ULONGLONG slept = 0;
    {
        const std::scoped_lock guard(m_lock);
        if (!m_system || !m_paused) return;
        const auto resumed = m_system->Resume();
        slept = GetTickCount64() - m_since;  // it counts while Windows sleeps, too
        m_log(resumed ? std::format(L"sleep: Windows is back after {} s, macOS goes on", slept / 1000) : L"sleep: " + resumed.error());
        if (!resumed) return;  // the second message of Windows tries once more
        m_paused = false;
    }
    m_awake(slept);
}

}  // namespace WM::Vmm
