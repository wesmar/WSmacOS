// WSmacOS © 2026 Marek Wesołowski - wesmar
// A machine running in a process of its own, "WSmacOS.exe start" or "install": it outlives the window
// that started it, and a failure of the graphics library does not take the window along.
#pragma once
#include "support/Common.h"
#include "support/Handle.h"
#include <functional>
#include <optional>
#include <string>
#include <thread>

namespace WM::Vmm {

// Signaled to ask macOS to turn off, and to cut its power (see Requests in vmm/Machine.h).
inline constexpr wchar_t kTurnOffEvent[] = L"Local\\WSmacOS.Machine.TurnOff";
inline constexpr wchar_t kCutEvent[] = L"Local\\WSmacOS.Machine.Cut";
inline constexpr wchar_t kPictureEvent[] = L"Local\\WSmacOS.Machine.Picture";
inline constexpr wchar_t kPaceEvent[] = L"Local\\WSmacOS.Machine.Pace", kPacedEvent[] = L"Local\\WSmacOS.Machine.Paced";
// A mutex that the process of the machine holds until its end, for whoever waits for that (see Claim).
inline constexpr wchar_t kRunning[] = L"Local\\WSmacOS.Machine.Running";
// Exists while the process does not run macOS, but moves it to another folder, or loads a newer WSmacOS.
inline constexpr wchar_t kErrandEvent[] = L"Local\\WSmacOS.Machine.Errand";
// The id of that process, a setting of the user, to find it again; 0: none.
inline constexpr wchar_t kProcessSetting[] = L"MachineProcess";
// The id of its virtual machine, a setting of the user; empty: it ended as it should.
inline constexpr wchar_t kMachineSetting[] = L"Machine";
// The program in macOS that did not end when macOS was asked to turn off, so that it stays on; empty: none, kCancelled:
// somebody chose Cancel. A setting of the user: Settings::Watch tells when it changes.
inline constexpr wchar_t kStaysSetting[] = L"MachineStays", kCancelled[] = L"*";
inline constexpr wchar_t kMemoryGiven[] = L"MemoryGiven";  // MB, by the process of the machine at its start

// The right to run the machine of this user, or to change what it is made of: one program at a time has it,
// and false says that another one does. It is asked who has the mutex, not whether it exists: a program that was killed
// keeps it for some seconds, until Windows has taken its memory apart. Given back by the thread that took it.
class Claim {
public:
    Claim();
    ~Claim() { Release(); }
    Claim(const Claim&) = delete;
    Claim& operator=(const Claim&) = delete;
    void Release() noexcept;
    explicit operator bool() const noexcept { return static_cast<bool>(m_running); }

private:
    KernelHandle m_running;
};

// Asks the machine of this session, whoever started it, to turn off, and returns when it is off. It fails when a program
// of macOS keeps it on. `cut`: at once, as if its power were cut.
Result<> TurnOff(bool cut);

class MachineProcess {
public:
    MachineProcess() = default;
    ~MachineProcess() { Forget(); }
    MachineProcess(const MachineProcess&) = delete;
    MachineProcess& operator=(const MachineProcess&) = delete;

    struct Line {
        Level level = Level::Info;
        std::wstring text;
        std::optional<int> percent;  // progress, not something for the log
    };
    // Both callbacks come from other threads: `line` for every line the process reports, `ended`
    // once when it is gone and has said everything.
    using LineFn = std::function<void(Line)>;
    using EndedFn = std::function<void()>;
    // `input` is what the process reads from its standard input: other programs cannot see it there.
    Result<> Start(const std::vector<std::wstring>& arguments, const std::string& input, LineFn line, EndedFn ended);
    // A machine that runs already, whoever started it; false when none is running.
    bool Find(EndedFn ended);
    // `cut`: at once, as if its power were cut; otherwise macOS is asked to turn off.
    void Stop(bool cut);
    [[nodiscard]] DWORD id() const noexcept { return GetProcessId(m_process.get()); }
    // Stops watching; the machine keeps running.
    void Forget();

    [[nodiscard]] bool running() const noexcept { return static_cast<bool>(m_process); }
    [[nodiscard]] bool own() const noexcept { return m_own; }  // not of a copy of this program in another folder
    [[nodiscard]] DWORD code() const noexcept;  // that it ended with; a fault is one of the numbers of Windows for that

private:
    void Watch(EndedFn ended);
    void Read(LineFn line);

    KernelHandle m_process;
    KernelHandle m_output;  // the read end of the machine's stdout
    EndedFn m_ended;
    HANDLE m_wait = nullptr;
    bool m_own = true;
    std::thread m_reader;
};

}  // namespace WM::Vmm
