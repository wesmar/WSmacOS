// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "guest/Commands.h"
#include "support/Text.h"
#include <algorithm>
#include <format>
#include <iterator>

namespace WM::Guest {
namespace {

// Administrators, and whoever sits at the computer: kPipeRights.
constexpr wchar_t kAccess[] = L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;0x12019b;;;IU)";
static_assert(kPipeRights == 0x12019B);

// The shell of the user who is logged in, or of the oldest account of this Mac. In the session of that
// user, so that the clipboard, "open" and the keychain work as in Terminal. "sudo -i" would change the
// text of a command: its variables would be empty and its lines one.
constexpr wchar_t kAsUser[] =
    LR"sh(u=$(stat -f %u /dev/console); [ "$u" -ge 500 ] || u=$(dscl . -list /Users UniqueID | awk '$2 > 500 && $1 !~ /^_/ { print $2 }' | sort -n | head -1); [ $# = 0 ] && exec launchctl asuser "$u" sudo -Hiu "#$u"; eval "cd ~$(id -un "$u")"; exec launchctl asuser "$u" sudo -Hu "#$u" /bin/zsh -l -c "$1")sh";

// The shell of root. Recovery has no zsh.
constexpr wchar_t kAsRoot[] = L"s=/bin/zsh; [ -x $s ] || s=/bin/bash; SHELL=$s exec $s -l \"$@\"";

// Asks the login window of macOS to turn off, which asks the programs of the user first. Its parameters are Apple events,
// the next one for when the login window refuses one: "rsdn" shows the question of the Apple menu (not while the screen is
// locked), "shut" does not. Then it listens what comes of it. It writes "asked", "cancelled", "stays <name>" when that program
// did not end, so that macOS stays on, and "ends" when all have: the Finder is the last one. It has to end then too, because
// macOS would wait 5 seconds for diskarbitrationd, which serves whoever uses NSWorkspace. 3: no event was taken.
// With "firm" in front of the events it says neither "cancelled" nor "stays" and ends with 4 instead.
constexpr wchar_t kAskLogin[] =
    LR"js(function run(events) {
    ObjC.import("AppKit"); ObjC.import("stdlib");
    const code = text => [...text].reduce((sum, c) => sum * 256 + c.charCodeAt(0), 0);
    const say = text => $.NSFileHandle.fileHandleWithStandardOutput.writeData($(text + "\n").dataUsingEncoding($.NSUTF8StringEncoding));
    const on = (name, then) => $.NSDistributedNotificationCenter.defaultCenter.addObserverForNameObjectQueueUsingBlock("com.apple.logout" + name, $(), $(), then);
    const firm = events[0] == "firm" && events.shift();
    try {
        on("Cancelled", () => { if (firm) $.exit(4); say("cancelled"); $.exit(0); });
        on("Interrupted", note => {
            if (firm) $.exit(4);
            const id = ObjC.unwrap(note.object);  // in small letters
            const program = $.NSWorkspace.sharedWorkspace.runningApplications.js.find(one => String(one.bundleIdentifier.js).toLowerCase() == id.toLowerCase());
            say("stays " + (program ? program.localizedName.js : id));
            $.exit(0);
        });
        $.NSWorkspace.sharedWorkspace.notificationCenter.addObserverForNameObjectQueueUsingBlock("NSWorkspaceDidTerminateApplicationNotification", $(), $(), note => {
            if (note.userInfo.objectForKey("NSWorkspaceApplicationKey").bundleIdentifier.js != "com.apple.finder") return;
            say("ends");
            $.exit(0);
        });
        const make = $.NSAppleEventDescriptor, login = make.descriptorWithBundleIdentifier("com.apple.loginwindow");
        const taken = events.some(event => {
            const reply = make.appleEventWithEventClassEventIDTargetDescriptorReturnIDTransactionID(code("aevt"), code(event), login, -1, 0).sendEventWithOptionsTimeoutError(3, 10, null);
            return !reply.isNil() && reply.paramDescriptorForKeyword(code("errn")).isNil();
        });
        if (!taken) $.exit(3);
    } catch (error) { $.exit(3); }
    say("asked");
    $.NSRunLoop.currentRunLoop.run;
})js";

// Turns macOS off as above; at once where nobody is logged in, and below the assistant that macOS shows after an update:
// it never ends by itself. Not when the listener was only hung up (a signal).
// With FIRM nothing keeps it on for longer than that many seconds: programs that wait for a lost graphics card never end.
constexpr wchar_t kTurnOff[] =
    LR"(export PATH=/usr/bin:/bin:/usr/sbin:/sbin; [ -z "$FIRM" ] || (trap '' HUP; sleep $FIRM; exec shutdown -h now) </dev/null >/dev/null 2>&1 & u=$(stat -f %u /dev/console); if [ "$u" -ge 500 ] && [ -x /usr/bin/osascript ] && ! pgrep -qx "Setup Assistant"; then launchctl asuser "$u" sudo -u "#$u" osascript -l JavaScript -e "$@"; r=$?; if [ $r = 0 ] || [ $r -gt 128 ]; then exit; fi; fi; echo ends; exec shutdown -h now)";

constexpr int kFirmSeconds = 12;

// Until the next start of macOS: two services that a virtual Mac has no use for, and that macOS waits for when it turns off.
// AirDrop's does not end without a Wi-Fi card (5 s). The other one paints the login screen of FileVault, which macOS refuses
// here, in the first minute after a login (up to 40 s). Recovery does not have them.
constexpr wchar_t kNoUse[] = L"for s in wifip2pd efilogin-helper; do launchctl bootout system/com.apple.$s; done 2>/dev/null; true";

}  // namespace

std::wstring ShellPipe() {
    DWORD session = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &session);
    return std::format(LR"(\\.\pipe\WSmacOS-shell-{})", session);
}

namespace {

bool IsAddress(std::wstring_view what) { return what.starts_with(L"http://") || what.starts_with(L"https://"); }

}  // namespace

bool IsIdentifier(std::wstring_view what) {
    return what.contains(L'.') && what.front() != L'.' && what.front() != L'-' && std::ranges::all_of(what, [](wchar_t c) {
               return (c >= L'0' && c <= L'9') || (c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z') || c == L'.' || c == L'-' || c == L'_';
           });
}

bool CanOpen(std::wstring_view what) {
    return !what.empty() && what.size() < 4096 && what.find_first_of(std::wstring_view(L"\0\r\n", 3)) == what.npos &&
           (IsAddress(what) || IsIdentifier(what) || (what.front() == L'/' && what.ends_with(L".app")));
}

std::wstring OpenLine(std::wstring_view what) {
    return kUntilDesktop + std::format(
                               L"u=$(stat -f %u /dev/console); exec launchctl asuser \"$u\" sudo -Hu \"#$u\" /usr/bin/open {}{}",
                               IsIdentifier(what) ? L"-b " : L"", Quote(what));
}

std::string WriteSize(Size size) { return Json::WriteLine(Json::Object{{L"columns", std::uint64_t{size.columns}}, {L"rows", std::uint64_t{size.rows}}}); }

std::optional<Size> ReadSize(const Json::Value& value) {
    const auto columns = value[L"columns"].UInt(), rows = value[L"rows"].UInt();
    if (!columns || !rows || *columns > UINT16_MAX || *rows > UINT16_MAX) return std::nullopt;
    return Size{static_cast<std::uint16_t>(*columns), static_cast<std::uint16_t>(*rows)};
}

std::string StartRequest::Write() const {
    Json::Object request{{L"line", line}, {L"root", root}};
    if (!open.empty()) request[L"open"] = open;
    if (patient) request[L"patient"] = true;
    if (apart) request[L"apart"] = true;
    if (terminal) {
        request[L"columns"] = std::uint64_t{terminal->columns};
        request[L"rows"] = std::uint64_t{terminal->rows};
    }
    return Json::WriteLine(request);
}

std::optional<StartRequest> StartRequest::Read(std::string_view text) {
    const auto request = Json::Parse(text);
    if (!request || !request->IsObject()) return std::nullopt;
    return StartRequest{request->StringOr(L"line"), (*request)[L"root"].Bool().value_or(false),    ReadSize(*request),
                        request->StringOr(L"open"), (*request)[L"patient"].Bool().value_or(false), (*request)[L"apart"].Bool().value_or(false)};
}

Command StartRequest::ForMac() const {
    Command command;
    command.terminal = terminal;
    command.environment = {L"TERM=xterm-256color", L"LANG=en_US.UTF-8"};
    if (!open.empty()) {
        command.words = {L"/bin/sh", L"-c", OpenLine(open)};
        command.terminal.reset();
    } else if (root) {
        command.words = {L"/bin/sh", L"-c", kAsRoot, L"sh"};
        command.environment.insert(command.environment.end(), {L"PATH=/usr/bin:/bin:/usr/sbin:/sbin", L"HOME=/var/root", L"USER=root", L"LOGNAME=root"});
        if (!line.empty()) command.words.insert(command.words.end(), {L"-c", line});
    } else {
        command.words = {L"/bin/sh", L"-c", kAsUser, L"sh"};
        if (!line.empty()) command.words.push_back(line);
    }
    return command;
}

// One "WSmacOS.exe shell" and what it runs. Two threads: this one hears the client, the other macOS.
class Commands::Session {
public:
    Session(Commands& owner) : m_owner(owner) {}
    ~Session() { if (m_over) SetEvent(m_over.get()); }

    Result<> Open(PipeServer::Instance instance) {
        m_over.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        if (!m_over) return Fail(ErrorText(L"CreateEvent", GetLastError()));
        return m_pipe.Open(ShellPipe(), kAccess, PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE, instance, m_owner.m_end.get());
    }
    [[nodiscard]] bool Accept() const { return m_pipe.Accept(); }
    void Run() { m_thread = std::jthread([this] { Work(); }); }
    [[nodiscard]] bool done() const noexcept { return m_done; }

private:
    void Work() {
        SetThreadDescription(GetCurrentThread(), L"WSmacOS shell");
        const ScopeExit leave([this] { m_done = true; });
        std::string part = Hear();
        const auto request = part.empty() || part[0] != static_cast<char>(Part::Start) ? std::nullopt : StartRequest::Read(std::string_view(part).substr(1));
        if (!request || (!request->open.empty() && !CanOpen(request->open))) return;
        if (request->open.empty() && !m_pipe.FromAdministrator()) return Say(Part::Failure, ToUtf8(Text::Get(IDS_ERR_RIGHTS)));
        if (request->apart && m_owner.m_apart && IsIdentifier(request->open)) {  // it waits for macOS itself, and the person sees that
            m_owner.m_apart(request->open);
            return Say(Part::Exit, "0");
        }
        if (request->patient || !request->open.empty()) {
            const HANDLE events[]{m_over.get(), m_owner.m_agent.listening()};
            if (WaitForMultipleObjects(static_cast<DWORD>(std::size(events)), events, FALSE, INFINITE) != WAIT_OBJECT_0 + 1) return;
        }
        auto process = Process::Start(m_owner.m_agent, m_owner.m_sockets, request->ForMac());
        if (!process) return Say(Part::Failure, ToUtf8(process.error()));

        std::jthread listener([&] { Listen(*process); });
        while (!(part = Hear()).empty()) {
            const std::string_view rest = std::string_view(part).substr(1);
            switch (static_cast<Part>(part[0])) {
            case Part::Input: {
                const HANDLE events[]{m_over.get(), process->in().writable()};
                if (WaitForMultipleObjects(static_cast<DWORD>(std::size(events)), events, FALSE, INFINITE) == WAIT_OBJECT_0 + 1) process->in().Write(rest);
                break;
            }
            case Part::InputEnd: process->in().Finish(); break;
            case Part::Resize:
                if (const auto value = Json::Parse(rest))
                    if (const auto size = ReadSize(*value)) process->Resize(*size);
                break;
            default: break;
            }
        }
        // The client is gone; what it ran ends as when a terminal is closed.
        if (WaitForSingleObject(m_over.get(), 0) != WAIT_OBJECT_0) {
            process->HangUp();
            SetEvent(m_over.get());
        }
    }

    void Listen(Process& process) {
        SetThreadDescription(GetCurrentThread(), L"WSmacOS shell output");
        std::vector<std::pair<Part, Stream*>> streams{{Part::Output, &process.out()}};
        if (process.err()) streams.emplace_back(Part::Error, process.err());
        while (!streams.empty()) {
            std::vector<HANDLE> events{m_over.get()};
            for (const auto& [part, stream] : streams) events.push_back(stream->readable());
            const DWORD event = WaitForMultipleObjects(static_cast<DWORD>(events.size()), events.data(), FALSE, INFINITE);
            if (event <= WAIT_OBJECT_0 || event >= WAIT_OBJECT_0 + events.size()) return;
            const auto at = streams.begin() + (event - WAIT_OBJECT_0 - 1);
            const auto bytes = at->second->Read();
            if (!bytes) streams.erase(at);
            else
                for (std::string_view rest = *bytes; !rest.empty(); rest.remove_prefix(std::min(rest.size(), kLongestPart)))
                    Say(at->first, rest.substr(0, kLongestPart));
        }
        const auto code = process.ExitCode();
        SetEvent(m_over.get());
        if (code) Say(Part::Exit, std::to_string(*code));
        else Say(Part::Failure, ToUtf8(code.error()));
    }

    // The next message of the client; empty when there is none any more.
    std::string Hear() {
        std::string part(kLongestPart + 1, '\0');
        part.resize(m_pipe.Read(std::as_writable_bytes(std::span(part))));
        return part;
    }
    void Say(Part kind, std::string_view text) const {
        std::string part(1, static_cast<char>(kind));
        part.append(text);
        (void)m_pipe.Write(std::as_bytes(std::span(part)));
    }

    Commands& m_owner;
    PipeServer m_pipe;
    KernelHandle m_over;
    std::atomic<bool> m_done = false;
    std::jthread m_thread;
};

Commands::Commands(AgentDevice& agent, SocketDevice& sockets, LogFn log, FarewellFn told)
    : m_agent(agent), m_sockets(sockets), m_log(std::move(log)), m_told(std::move(told)) {}

Commands::~Commands() {
    if (m_end) SetEvent(m_end.get());  // the destructors of the threads join
}

Result<> Commands::Open() {
    m_end.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    m_again.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!m_end || !m_again) return Fail(ErrorText(Text::Get(IDS_ERR_DEVICE), GetLastError()));
    m_next = std::make_unique<Session>(*this);
    return m_next->Open(PipeServer::Instance::FirstOfMany);
}

void Commands::Start(std::string script, bool always, HeardFn heard, GreetedFn greeted) {
    if (!script.empty()) m_script = std::jthread([this, always, script = std::move(script), heard = std::move(heard)] { RunScripts(script, always, heard); });
    if (greeted)
        m_greeter = std::jthread([this, greeted = std::move(greeted)] {
            SetThreadDescription(GetCurrentThread(), L"WSmacOS greeting");
            do {
                if (!Wait(m_agent.listening())) return;
                if (m_log) m_log(Text::Get(IDS_LOG_ANSWERS));
                static_cast<void>(RunLine(kNoUse));
                greeted();
            } while (Wait(m_agent.silent()));
        });
    m_server = std::jthread([this] { Serve(); });
}

void Commands::Serve() {
    SetThreadDescription(GetCurrentThread(), L"WSmacOS shells");
    while (m_next->Accept()) {
        std::erase_if(m_sessions, [](const auto& session) { return session->done(); });
        auto next = std::make_unique<Session>(*this);
        const auto opened = next->Open(PipeServer::Instance::Another);
        m_sessions.push_back(std::move(m_next));
        m_sessions.back()->Run();
        if (!opened) {
            if (m_log) m_log(opened.error());
            return;
        }
        m_next = std::move(next);
    }
}

bool Commands::TurnOff(bool question, bool firm) {
    if (WaitForSingleObject(m_agent.listening(), 0) != WAIT_OBJECT_0) return false;
    if (m_asked.exchange(true)) return true;
    if (m_farewell.joinable()) {  // it may still listen what came of the last time
        SetEvent(m_again.get());
        m_farewell.join();
        ResetEvent(m_again.get());
    }
    m_farewell = std::jthread([this, question, firm] {
        SetThreadDescription(GetCurrentThread(), L"WSmacOS farewell");
        const ScopeExit answered([this] { m_asked = false; });
        m_ends = false;
        m_told(Farewell::Begins, {});
        Command command{.words = {L"/bin/sh", L"-c", kTurnOff, L"sh", kAskLogin}, .environment = {L"LANG=en_US.UTF-8"}, .terminal = Size{200, 50}};
        if (firm) {
            command.environment.push_back(std::format(L"FIRM={}", kFirmSeconds));
            command.words.push_back(L"firm");
        } else if (question) command.words.push_back(L"rsdn");
        command.words.push_back(L"shut");
        auto process = Process::Start(m_agent, m_sockets, command);
        if (!process) return;
        const bool over = ReadLines(*process, m_again.get(), [this](std::string_view line) {
            static constexpr std::string_view kStays = "stays ";
            if (line == "asked") m_asked = false;
            else if (line == "ends") m_ends = true;
            else if (line == "cancelled") m_told(Farewell::Cancelled, {});
            else if (line.starts_with(kStays)) m_told(Farewell::Stays, FromUtf8(line.substr(kStays.size())));
            else if (m_log) m_log(L"macOS: " + FromUtf8(line));
        });
        if (!over) process->HangUp();
    });
    return true;
}

bool Commands::Wait(HANDLE event, HANDLE instead) const {
    const HANDLE events[]{m_end.get(), event, instead};
    return WaitForMultipleObjects(instead ? 3 : 2, events, FALSE, INFINITE) == WAIT_OBJECT_0 + 1;
}

bool Commands::ReadLines(const Process& process, HANDLE until, const HeardFn& heard) const {
    std::string line;
    while (Wait(process.out().readable(), until)) {
        const auto bytes = process.out().Read();
        if (!bytes) {
            if (!line.empty() && heard) heard(line);
            return true;
        }
        for (const char c : *bytes)
            if (c != '\n' && c != '\r') line += c;
            else if (!line.empty()) {
                if (heard) heard(line);
                line.clear();
            }
    }
    return false;
}

void Commands::RunScripts(const std::string& script, bool always, const HeardFn& heard) {
    SetThreadDescription(GetCurrentThread(), L"WSmacOS script");
    do {
        if (!Wait(m_agent.listening())) return;
        RunScript(script, heard);
    } while (always && Wait(m_agent.silent()));
}

void Commands::RunScript(const std::string& script, const HeardFn& heard) {
    // With a terminal the programs of the script write each line when they have it.
    auto process = Process::Start(m_agent, m_sockets, {.words = {L"/bin/bash", L"-c", FromUtf8(script)}, .environment = {}, .terminal = Size{200, 50}});
    if (!process) {
        if (m_log) m_log(process.error());
        return;
    }
    ReadLines(*process, nullptr, heard);
}

void Commands::SetClock() {
    if (WaitForSingleObject(m_agent.listening(), 0) != WAIT_OBJECT_0) return;
    m_clock = std::jthread([this] {
        FILETIME file{};
        GetSystemTimePreciseAsFileTime(&file);
        ULARGE_INTEGER now{{file.dwLowDateTime, file.dwHighDateTime}};
        now.QuadPart += 5'000'000;  // `date` takes whole seconds; the nearest one. macOS corrects the rest by its own server
        file = {now.LowPart, now.HighPart};
        SYSTEMTIME t{};
        FileTimeToSystemTime(&file, &t);
        const auto set = RunLine(std::format(L"date -u {:02}{:02}{:02}{:02}{:04}.{:02} >/dev/null", t.wMonth, t.wDay, t.wHour, t.wMinute, t.wYear, t.wSecond));
        if (m_log)
            m_log(
                set ? std::format(L"sleep: the clock of macOS is set to {:02}:{:02}:{:02} UTC", t.wHour, t.wMinute, t.wSecond)
                    : L"sleep: the clock of macOS: " + set.error());
    });
}

Result<std::string> Commands::RunLine(std::wstring line) {
    auto process = Process::Start(
        m_agent, m_sockets, {.words = {L"/bin/sh", L"-c", std::move(line)}, .environment = {L"PATH=/usr/bin:/bin:/usr/sbin:/sbin"}, .terminal = {}});
    if (!process) return Fail(process.error());
    process->in().Finish();
    std::string said;
    for (;;) {
        if (!Wait(process->out().readable())) return Fail(ErrorText(L"macOS", ERROR_OPERATION_ABORTED));
        const auto bytes = process->out().Read();
        if (!bytes) break;
        said += *bytes;
    }
    const auto code = process->ExitCode();
    if (!code) return Fail(code.error());
    return *code ? Fail(std::format(L"macOS: {}", *code)) : Result<std::string>(std::move(said));
}

}  // namespace WM::Guest
