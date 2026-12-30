// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "guest/Process.h"
#include "resources/resource.h"
#include "support/Text.h"
#include <span>

namespace WM::Guest {
namespace {

constexpr std::uint64_t kHangUp = 1, kWindowChange = 28;  // signals
constexpr int kExitQuestions = 500;

// What the agent takes in one piece (see AgentDevice::Greet), without the rest of the question.
constexpr std::size_t kLongest = 512;
constexpr DWORD kPatience = 10'000;  // milliseconds

// A longer command comes as a line of the shell: through the socket of the errors, which goes both ways, so that nothing is
// taken from the input of the program. A terminal has only one socket; the line comes from a file then, "$0".
constexpr wchar_t kTake[] = L"eval \"$(/bin/cat <&2)\"", kTakeFile[] = LR"(line=$(/bin/cat "$0"); /bin/rm "$0"; eval "$line")";
// Not in /tmp: macOS empties that while it starts. A file stays only when nobody came for it. Recovery has no mktemp; with -C
// the shell writes no file that is there already.
constexpr wchar_t kKeep[] = LR"(find /var/tmp/WSmacOS.* -mmin +1 -delete 2>/dev/null; umask 77; set -C; f=/var/tmp/WSmacOS.$$.$RANDOM; cat >$f && echo $f)";

Json::Array List(std::span<const std::wstring> texts) { return {texts.begin(), texts.end()}; }

Json::Object Window(Size size) { return {{L"columns", std::uint64_t{size.columns}}, {L"rows", std::uint64_t{size.rows}}}; }

}  // namespace

std::wstring Quote(std::wstring_view text) {
    std::wstring quoted = L"'";
    for (const wchar_t c : text) c == L'\'' ? quoted += L"'\\''" : quoted += c;
    return quoted + L"'";
}

Result<Process> Process::Start(AgentDevice& agent, SocketDevice& sockets, const Command& command) {
    if (Json::WriteLine(Json::Array{List(command.words), List(command.environment)}).size() <= kLongest) return StartShort(agent, sockets, command);
    std::wstring line = command.environment.empty() ? L"" : L"export";
    for (const std::wstring& one : command.environment) line += L' ' + Quote(one);
    line += command.environment.empty() ? L"exec" : L"; exec";
    for (const std::wstring& word : command.words) line += L' ' + Quote(word);
    Command taker{.words = {L"/bin/bash", L"-c", kTake}, .environment = {}, .terminal = command.terminal};
    if (command.terminal) {
        auto file = Keep(agent, sockets, ToUtf8(line));
        if (!file) return Fail(file.error());
        taker.words = {L"/bin/bash", L"-c", kTakeFile, std::move(*file)};
    }
    auto process = StartShort(agent, sockets, taker);
    if (process && !command.terminal) {
        process->m_err->Write(ToUtf8(line));
        process->m_err->Finish();
    }
    return process;
}

// Writes the bytes into a file that only root can read, and returns its name.
Result<std::wstring> Process::Keep(AgentDevice& agent, SocketDevice& sockets, std::string_view bytes) {
    const auto process = StartShort(agent, sockets, {.words = {L"/bin/sh", L"-c", kKeep}, .environment = {L"PATH=/usr/bin:/bin"}, .terminal = {}});
    if (!process) return Fail(process.error());
    process->in().Write(bytes);
    process->in().Finish();
    std::string name;
    const HANDLE events[]{process->out().readable(), agent.silent()};
    while (WaitForMultipleObjects(static_cast<DWORD>(std::size(events)), events, FALSE, kPatience) == WAIT_OBJECT_0) {
        if (const auto part = process->out().Read()) name += *part;
        else if (name.ends_with('\n')) return FromUtf8(std::string_view(name).substr(0, name.size() - 1));
        else break;
    }
    return Fail(Text::Get(IDS_NO_AGENT));
}

Result<Process> Process::StartShort(AgentDevice& agent, SocketDevice& sockets, const Command& command) {
    Process process(agent);
    Json::Object arguments{{L"path", command.words.front()}, {L"arg", List(std::span(command.words).subspan(1))}, {L"env", List(command.environment)}};
    const auto connect = [&](std::unique_ptr<Stream>& stream, const wchar_t* key) -> Result<> {
        auto expected = sockets.Expect();
        if (!expected) return Fail(expected.error());
        stream = std::move(*expected);
        arguments[key] = stream->address();
        return {};
    };
    Result<> connected;
    if (command.terminal) {
        arguments[L"apple-pty"] = true;
        arguments[L"apple-window-size"] = Window(*command.terminal);
        connected = connect(process.m_out, L"apple-vsock-stdio");
    } else {
        connected = connect(process.m_in, L"apple-stdin");
        if (connected) connected = connect(process.m_out, L"apple-stdout");
        if (connected) connected = connect(process.m_err, L"apple-stderr");
    }
    if (!connected) return Fail(connected.error());
    const auto started = agent.Ask(L"guest-exec", std::move(arguments));
    if (!started) return Fail(started.error());
    const auto id = started->RequireUInt(L"pid");
    if (!id) return Fail(id.error());
    process.m_id = *id;
    return process;
}

void Process::Resize(Size size) const {
    (void)m_agent->Ask(L"apple-guest-signal-pid", {{L"pid", m_id}, {L"signal", kWindowChange}, {L"apple-window-size", Window(size)}});
}

void Process::HangUp() const { (void)m_agent->Ask(L"apple-guest-signal-pid", {{L"pid", m_id}, {L"signal", kHangUp}}); }

Result<std::uint32_t> Process::ExitCode() const {
    // Its streams end a moment before the agent hears of the end of the process: each question takes about as long.
    for (int i = 0; i < kExitQuestions; ++i) {
        const auto status = m_agent->Ask(L"guest-exec-status", {{L"pid", m_id}});
        if (!status) return Fail(status.error());
        if (!(*status)[L"exited"].Bool().value_or((*status)[L"exited"].UInt().value_or(0) != 0)) continue;
        if (const auto signal = (*status)[L"signal"].UInt()) return static_cast<std::uint32_t>(128 + *signal);
        return static_cast<std::uint32_t>((*status)[L"exitcode"].UInt().value_or(0));
    }
    return 0;
}

}  // namespace WM::Guest
