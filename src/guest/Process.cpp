// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "guest/Process.h"
#include <span>

namespace WM::Guest {
namespace {

constexpr std::uint64_t kHangUp = 1, kWindowChange = 28;  // signals
constexpr int kExitQuestions = 500;

Json::Array List(std::span<const std::wstring> texts) { return {texts.begin(), texts.end()}; }

Json::Object Window(Size size) { return {{L"columns", std::uint64_t{size.columns}}, {L"rows", std::uint64_t{size.rows}}}; }

}  // namespace

Result<Process> Process::Start(AgentDevice& agent, SocketDevice& sockets, const Command& command) {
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

void Process::Resize(Size size) const { (void)m_agent->Ask(L"apple-guest-signal-pid", {{L"pid", m_id}, {L"signal", kWindowChange}, {L"apple-window-size", Window(size)}}); }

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
