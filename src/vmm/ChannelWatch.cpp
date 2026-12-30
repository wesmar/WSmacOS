// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "vmm/ChannelWatch.h"
#include <algorithm>
#include <cstring>
#include <format>
#include <span>
#include <utility>

#pragma comment(lib, "advapi32.lib")

namespace WM::Vmm {
namespace {

// "Microsoft.Windows.HyperV.VMBus"
constexpr GUID kDriver{0x2ed5c5df, 0x6026, 0x4e25, {0x9f, 0xb1, 0x9a, 0x08, 0x70, 0x11, 0x25, 0xf3}};
constexpr wchar_t kName[] = L"WSmacOS channels";
constexpr std::uint32_t kStatusOfHypervisor = 0xC035'0000;

struct Properties {
    EVENT_TRACE_PROPERTIES of{};
    wchar_t name[std::size(kName)]{};

    Properties() {
        of.Wnode.BufferSize = sizeof *this;
        of.Wnode.Flags = WNODE_FLAG_TRACED_GUID;
        of.Wnode.ClientContext = 1;  // the performance counter
        of.LoggerNameOffset = offsetof(Properties, name);
        // Errors of one driver: hardly one in a day, but that one is wanted at once.
        of.LogFileMode = EVENT_TRACE_REAL_TIME_MODE | EVENT_TRACE_NO_PER_PROCESSOR_BUFFERING;
        of.FlushTimer = 1;  // second, the least
        of.BufferSize = 4;  // KB
        of.MinimumBuffers = 2;
        of.MaximumBuffers = 8;
    }
};

}  // namespace

ChannelWatch::ChannelWatch(LogFn log) : m_log(std::move(log)), m_refused(CreateEventW(nullptr, FALSE, FALSE, nullptr)) {
    if (const DWORD error = Listen()) m_log(std::format(L"channels: Windows does not tell of them ({})", error));
}

ChannelWatch::~ChannelWatch() {
    if (m_reader != INVALID_PROCESSTRACE_HANDLE) CloseTrace(m_reader);
    if (m_session) {
        Properties properties;
        ControlTraceW(m_session, nullptr, &properties.of, EVENT_TRACE_CONTROL_STOP);
    }
    if (m_thread.joinable()) m_thread.join();
}

DWORD ChannelWatch::Listen() {
    // One that a killed program left behind would stay until Windows restarts.
    Properties old;
    ControlTraceW(0, kName, &old.of, EVENT_TRACE_CONTROL_STOP);

    Properties properties;
    if (const ULONG error = StartTraceW(&m_session, kName, &properties.of); error != ERROR_SUCCESS) {
        m_session = 0;
        return error;
    }
    if (const ULONG error = EnableTraceEx2(m_session, &kDriver, EVENT_CONTROL_CODE_ENABLE_PROVIDER, TRACE_LEVEL_ERROR, 0, 0, 0, nullptr);
        error != ERROR_SUCCESS)
        return error;
    wchar_t name[std::size(kName)]{};
    std::ranges::copy(kName, name);
    EVENT_TRACE_LOGFILEW from{};
    from.LoggerName = name;
    from.ProcessTraceMode = PROCESS_TRACE_MODE_REAL_TIME | PROCESS_TRACE_MODE_EVENT_RECORD;
    from.EventRecordCallback = OnEvent;
    from.Context = this;
    m_reader = OpenTraceW(&from);
    if (m_reader == INVALID_PROCESSTRACE_HANDLE) return GetLastError();
    m_thread = std::thread([this] {
        SetThreadDescription(GetCurrentThread(), L"WSmacOS channels");
        ProcessTrace(&m_reader, 1, nullptr, nullptr);
    });
    return ERROR_SUCCESS;
}

void ChannelWatch::Follow(const GUID& machine) {
    const std::scoped_lock guard(m_lock);
    m_machine = machine;
    ResetEvent(m_refused.get());
}

void WINAPI ChannelWatch::OnEvent(EVENT_RECORD* record) { static_cast<ChannelWatch*>(record->UserContext)->Look(*record); }

// The errors have different fields, and these are not documented. Those of a refused connection contain the identity
// of the machine and a status of the hypervisor.
void ChannelWatch::Look(const EVENT_RECORD& record) {
    if (!IsEqualGUID(record.EventHeader.ProviderId, kDriver)) return;
    const std::span data(static_cast<const std::byte*>(record.UserData), record.UserDataLength);
    const std::scoped_lock guard(m_lock);
    if (std::ranges::search(data, std::as_bytes(std::span(&m_machine, 1))).empty()) return;
    for (std::size_t at = 0; at + sizeof(std::uint32_t) <= data.size(); ++at) {
        std::uint32_t status = 0;
        std::memcpy(&status, data.data() + at, sizeof status);
        if ((status & 0xFFFF'0000) != kStatusOfHypervisor) continue;
        m_log(std::format(L"channels: the hypervisor refused a connection of the machine, 0x{:08X}", status));
        m_machine = {};  // two functions of the driver tell of the same
        SetEvent(m_refused.get());
        return;
    }
}

}  // namespace WM::Vmm
