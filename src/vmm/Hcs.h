// WSmacOS © 2026 Marek Wesołowski - wesmar
// A virtual machine of the Host Compute System (computecore.dll), the API below Hyper-V Manager.
// Every call is an operation that HCS completes; waiting for one is a wait on the operation itself.
#pragma once
#include "support/Common.h"
#include "support/Handle.h"
#include "support/Json.h"
#include <Windows.h>
#include <computecore.h>
#include <atomic>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace WM::Hcs {

// Lets the virtual machine `id` open files (its worker process runs under its own account) until the
// object goes. Every machine has a new id, so entries left behind would pile up in the files' ACLs.
class FileAccess {
public:
    explicit FileAccess(std::wstring id) : m_id(std::move(id)) {}
    ~FileAccess();
    FileAccess(const FileAccess&) = delete;
    FileAccess& operator=(const FileAccess&) = delete;

    Result<> Grant(const std::wstring& path);

private:
    const std::wstring m_id;
    std::vector<std::wstring> m_paths;
};

class System {
public:
    System() = default;
    ~System() { Close(); }
    System(const System&) = delete;
    System& operator=(const System&) = delete;

    Result<> Create(const std::wstring& id, const Json::Value& configuration);
    // `exited` is signaled when the virtual machine is gone, whatever ended it. `crashed` gets what its system told
    // Hyper-V about a crash, on a thread of HCS while the machine is still there. Hyper-V ends it 2 s later.
    using CrashFn = std::function<void(std::span<const std::uint64_t> parameters, const std::wstring& text)>;
    Result<> Watch(HANDLE exited, LogFn log, CrashFn crashed);
    Result<> Start();
    // The machine stands still, its clocks too, and goes on from there.
    Result<> Pause();
    Result<> Resume();
    Result<> Terminate();
    void Close() noexcept;

    // The guest restarted itself, which ends the machine like turning it off does. Valid once `exited` is signaled.
    [[nodiscard]] bool restarted() const noexcept { return m_restarted; }

    [[nodiscard]] HCS_SYSTEM get() const noexcept { return m_system; }

private:
    static void CALLBACK OnEvent(HCS_EVENT* event, void* context);

    HCS_SYSTEM m_system = nullptr;
    HANDLE m_exited = nullptr;  // not owned
    std::atomic<bool> m_restarted = false;
    LogFn m_log;
    CrashFn m_crashed;
};

// Ends the machine of a program that was ended by force, which holds its files until then. Hyper-V does that, too, but
// takes some seconds. `patience`: in ms.
void EndOrphan(const std::wstring& id, DWORD patience, const LogFn& log);

}  // namespace WM::Hcs
