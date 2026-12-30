// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "vmm/MachineProcess.h"
#include "support/Child.h"
#include "support/Settings.h"
#include "support/Text.h"
#include <array>
#include <filesystem>
#include <string_view>

namespace WM::Vmm {
namespace {

// "[WARN] text" or "[ 42%] text", as the command line writes it (app/Console.cpp, app/Cli.cpp).
MachineProcess::Line Split(std::string_view line) {
    static constexpr std::pair<std::string_view, Level> kTags[]{
        {"[INFO] ", Level::Info}, {"[ OK ] ", Level::Success}, {"[WARN] ", Level::Warning}, {"[FAIL] ", Level::Error}};
    for (const auto& [tag, level] : kTags)
        if (line.starts_with(tag)) return {level, FromUtf8(line.substr(tag.size())), {}};
    if (line.size() > 7 && line.starts_with('[') && line.substr(4, 3) == "%] ")
        return {Level::Info, FromUtf8(line.substr(7)), std::atoi(std::string(line.substr(1, 3)).c_str())};
    return {Level::Info, FromUtf8(line), {}};
}

// The process that the settings of this user name, and its file. The number may belong to another program by now.
struct Owner {
    KernelHandle process;
    std::filesystem::path file;
};
std::optional<Owner> FindOwner(DWORD id) {
    Owner owner{KernelHandle(id ? OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, id) : nullptr), {}};
    std::wstring name(32768, L'\0');
    DWORD length = static_cast<DWORD>(name.size());
    if (!owner.process || !QueryFullProcessImageNameW(owner.process.get(), 0, name.data(), &length)) return {};
    name.resize(length);
    owner.file = std::move(name);
    if (_wcsicmp(owner.file.filename().c_str(), std::filesystem::path(ModulePath()).filename().c_str()) != 0) return {};
    return owner;
}

// The mutex is seen in one Windows session only, and the same user may have two, over the network for one.
bool RunsInOtherSession() {
    const DWORD id = WM::Settings::ReadDword(kProcessSetting, 0);
    DWORD theirs = 0, own = 0;
    return FindOwner(id) && ProcessIdToSessionId(id, &theirs) && ProcessIdToSessionId(GetCurrentProcessId(), &own) && theirs != own;
}

}  // namespace

Claim::Claim() : m_running(CreateMutexW(nullptr, FALSE, kRunning)) {
    constexpr DWORD kMomentMs = 500;  // who waited for the end of the last one has it, too, until it is given back
    if (const DWORD got = m_running ? WaitForSingleObject(m_running.get(), kMomentMs) : WAIT_FAILED; got != WAIT_OBJECT_0 && got != WAIT_ABANDONED)
        m_running.reset();
    if (RunsInOtherSession()) Release();
}

void Claim::Release() noexcept {
    if (m_running) ReleaseMutex(m_running.get());
    m_running.reset();
}

Result<> TurnOff(bool cut) {
    const KernelHandle running(OpenMutexW(SYNCHRONIZE, FALSE, kRunning)), event(OpenEventW(EVENT_MODIFY_STATE, FALSE, cut ? kCutEvent : kTurnOffEvent));
    if (!running || !event) return Fail(Text::Get(IDS_NOT_RUNNING));
    WM::Settings::Write(kStaysSetting, {});
    const KernelHandle stays(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    const WM::Settings::Watch watch([&] {
        if (!WM::Settings::Read(kStaysSetting).empty()) SetEvent(stays.get());
    });
    if (!SetEvent(event.get())) return Fail(ErrorText(L"SetEvent", GetLastError()));
    const HANDLE ends[]{running.get(), stays.get()};  // the mutex is held, so when it comes its owner has ended
    if (WaitForMultipleObjects(2, ends, FALSE, INFINITE) == WAIT_OBJECT_0 + 1) {
        const std::wstring program = WM::Settings::Read(kStaysSetting);
        return Fail(program == kCancelled ? Text::Get(IDS_STAYS_TITLE) : Text::Format(IDS_STAYS, program));
    }
    ReleaseMutex(running.get());
    return {};
}

Result<> MachineProcess::Start(const std::vector<std::wstring>& arguments, const std::string& input, LineFn line, EndedFn ended) {
    auto child = StartSelf(arguments, input);
    if (!child) return Fail(child.error());
    Forget();
    m_process = std::move(child->process);
    m_own = true;
    m_output = std::move(child->output);
    Read(std::move(line));
    Watch(std::move(ended));
    return {};
}

bool MachineProcess::Find(EndedFn ended) {
    if (const KernelHandle running(OpenMutexW(SYNCHRONIZE, FALSE, kRunning)); !running) return false;
    else if (WaitForSingleObject(running.get(), 0) != WAIT_TIMEOUT) {
        ReleaseMutex(running.get());
        return false;
    }
    auto owner = FindOwner(WM::Settings::ReadDword(kProcessSetting, 0));
    if (!owner) return false;
    Forget();
    m_own = _wcsicmp(owner->file.c_str(), std::filesystem::path(ModulePath()).c_str()) == 0;
    m_process = std::move(owner->process);
    Watch(std::move(ended));
    return true;
}

DWORD MachineProcess::code() const noexcept {
    DWORD code = 0;
    return GetExitCodeProcess(m_process.get(), &code) ? code : 0;
}

void MachineProcess::Stop(bool cut) {
    if (const KernelHandle stop(OpenEventW(EVENT_MODIFY_STATE, FALSE, cut ? kCutEvent : kTurnOffEvent)); stop) SetEvent(stop.get());
}

void MachineProcess::Watch(EndedFn ended) {
    m_ended = std::move(ended);
    RegisterWaitForSingleObject(
        &m_wait, m_process.get(),
        [](void* context, BOOLEAN) {
            auto& self = *static_cast<MachineProcess*>(context);
            // The pipe ends with the process: its last lines come first.
            if (self.m_reader.joinable()) WaitForSingleObject(self.m_reader.native_handle(), INFINITE);
            self.m_ended();
        },
        this, INFINITE, WT_EXECUTEONLYONCE | WT_EXECUTELONGFUNCTION);
}

void MachineProcess::Read(LineFn line) {
    m_reader = std::thread([output = m_output.get(), line = std::move(line)] {
        std::string rest;
        std::array<char, 4096> buffer;
        DWORD read = 0;
        while (ReadFile(output, buffer.data(), static_cast<DWORD>(buffer.size()), &read, nullptr) && read) {
            rest.append(buffer.data(), read);
            for (std::size_t end; (end = rest.find('\n')) != std::string::npos; rest.erase(0, end + 1)) {
                std::string_view text(rest.data(), end);
                if (text.ends_with('\r')) text.remove_suffix(1);
                if (auto message = Split(text); !message.text.empty()) line(std::move(message));
            }
        }
    });
}

void MachineProcess::Forget() {
    if (m_wait) UnregisterWaitEx(std::exchange(m_wait, nullptr), INVALID_HANDLE_VALUE);  // waits for a callback in flight
    if (m_reader.joinable()) {
        // A machine that keeps running keeps its end of the pipe open: the read is ended here.
        while (WaitForSingleObject(m_reader.native_handle(), 0) == WAIT_TIMEOUT && !CancelSynchronousIo(m_reader.native_handle())) SwitchToThread();
        m_reader.join();
    }
    m_output.reset();
    m_process.reset();
}

}  // namespace WM::Vmm
