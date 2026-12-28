// WSmacOS © 2026 Marek Wesołowski - wesmar
// What runs in macOS for Windows: the script of the start, as soon as macOS listens for the first
// time, and the programs of every "WSmacOS.exe shell", which talks to the machine through a pipe.
#pragma once
#include "guest/Process.h"
#include "support/PipeServer.h"
#include <atomic>
#include <list>
#include <string>
#include <thread>

namespace WM::Guest {

// The first byte of a message in the pipe says what the rest of it is.
enum class Part : char {
    Start = 's',      // from the shell: JSON, see StartRequest
    Input = 'i',      // bytes
    InputEnd = 'e',
    Resize = 'r',     // JSON: columns, rows
    Output = 'o',     // from the machine: bytes
    Error = 'x',      // bytes of the standard error
    Exit = 'c',       // the exit code, as text
    Failure = 'f',    // why it did not start or end well, as text
};
inline constexpr std::size_t kLongestPart = 1u << 15;

struct StartRequest {
    std::wstring line;  // for a shell; empty: the shell itself, to type in
    bool root = false;  // instead of the user of macOS
    std::optional<Size> terminal;
    std::wstring open;  // instead of a line: see CanOpen. All that is allowed without administrator rights
    bool patient = false;  // waits until macOS listens; `open` always does
    bool apart = false;    // `open` is an application by its identifier, and its windows become windows of Windows

    [[nodiscard]] std::string Write() const;
    static std::optional<StartRequest> Read(std::string_view text);
    // The programs that do it.
    [[nodiscard]] Command ForMac() const;
};

[[nodiscard]] std::string WriteSize(Size size);
[[nodiscard]] std::optional<Size> ReadSize(const Json::Value& value);
[[nodiscard]] std::wstring ShellPipe();
// Of an application: com.apple.Safari.
[[nodiscard]] bool IsIdentifier(std::wstring_view what);
// The identifier of an application, its path, or an address of the web.
[[nodiscard]] bool CanOpen(std::wstring_view what);
// Opens it in the session of the user of macOS, as soon as there is one. For the shell of root.
[[nodiscard]] std::wstring OpenLine(std::wstring_view what);

// Ends when a user of macOS is logged in and the desktop is there. For the shell of root.
inline constexpr wchar_t kUntilDesktop[] =
    LR"(/usr/bin/notifyutil -1 com.apple.system.loginwindow.desktopUp >/dev/null & n=$!; u=$(stat -f %u /dev/console); { [ "$u" -ge 500 ] && kill $n; wait $n; } 2>/dev/null; )";

// The rights of a client on the pipe. Not GENERIC_WRITE: with it, anybody could serve the pipe in our place.
inline constexpr DWORD kPipeRights = FILE_GENERIC_READ | (FILE_GENERIC_WRITE & ~FILE_CREATE_PIPE_INSTANCE);

class Commands {
public:
    // `heard`: a line that the script of the start wrote.
    using HeardFn = std::function<void(std::string_view line)>;
    // Opens an application in windows of its own.
    using ApartFn = std::function<void(std::wstring app)>;
    // Runs a line in a shell of root and returns all that it writes. Fails when the line does.
    using RunFn = std::function<Result<std::string>(std::wstring line)>;
    using GreetedFn = std::function<void()>;

    // macOS is about to be asked to turn off, and what came of it: somebody chose Cancel, or `program` did not end, so that
    // macOS stays on. By a thread of its own.
    enum class Farewell { Begins, Cancelled, Stays };
    using FarewellFn = std::function<void(Farewell what, const std::wstring& program)>;

    Commands(AgentDevice& agent, SocketDevice& sockets, LogFn log, FarewellFn told);
    ~Commands();
    Commands(const Commands&) = delete;
    Commands& operator=(const Commands&) = delete;

    Result<> Open();
    void Apart(ApartFn open) { m_apart = std::move(open); }  // before Start; without it they open on the desktop of macOS
    // `always`: the script runs at each start of macOS, not only at the first.
    // `greeted`: called at each start of macOS, as soon as it listens, by a thread of its own.
    void Start(std::string script, bool always, HeardFn heard, GreetedFn greeted);
    // macOS turns off as by its Apple menu: programs end by themselves and may ask about unsaved work. With
    // `question` it asks the person first. False: macOS does not listen. `firm`: no question, and a program that does not
    // end keeps it on for some seconds only.
    bool TurnOff(bool question, bool firm = false);
    // The time of the day of Windows, for a macOS that stood still. When it does not listen yet, it looks itself.
    void SetClock();
    // It was asked to turn off, and all programs have ended: nothing can stop it any more.
    [[nodiscard]] bool ends() const noexcept { return m_ends; }

private:
    class Session;

    void RunScripts(const std::string& script, bool always, const HeardFn& heard);
    void RunScript(const std::string& script, const HeardFn& heard);
    [[nodiscard]] Result<std::string> RunLine(std::wstring line);
    [[nodiscard]] bool Wait(HANDLE event, HANDLE instead = nullptr) const;  // false: it is over, or `instead` came
    // Every line it writes, until it ends; false: it is over before that, or `until` came.
    bool ReadLines(const Process& process, HANDLE until, const HeardFn& heard) const;
    void Serve();

    AgentDevice& m_agent;
    SocketDevice& m_sockets;
    LogFn m_log;
    FarewellFn m_told;
    ApartFn m_apart;
    KernelHandle m_end, m_again;  // everything ends; macOS is asked once more to turn off
    std::unique_ptr<Session> m_next;  // waits for a client
    std::list<std::unique_ptr<Session>> m_sessions;
    std::atomic<bool> m_asked = false;  // to turn off, and has not answered yet
    std::atomic<bool> m_ends = false;
    std::jthread m_script, m_greeter, m_server, m_farewell, m_clock;
};

}  // namespace WM::Guest
