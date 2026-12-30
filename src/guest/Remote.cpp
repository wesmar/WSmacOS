// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "guest/Remote.h"
#include "support/Text.h"
#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <iterator>
#include <thread>
#include <utility>

namespace WM::Guest {

bool MachineListens() { return WaitNamedPipeW(ShellPipe().c_str(), 1) || GetLastError() != ERROR_FILE_NOT_FOUND; }

Result<> Remote::Open(const StartRequest& request) {
    const std::wstring name = ShellPipe();
    while (true) {
        m_pipe.reset(
            CreateFileW(name.c_str(), kPipeRights, 0, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr));
        if (m_pipe) break;
        const DWORD error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND) return Fail(Text::Get(IDS_NOT_RUNNING));
        if (error != ERROR_PIPE_BUSY || !WaitNamedPipeW(name.c_str(), NMPWAIT_USE_DEFAULT_WAIT)) return Fail(ErrorText(L"shell", error));
    }
    DWORD mode = PIPE_READMODE_MESSAGE;
    m_heard.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    m_said.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    m_over.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!m_heard || !m_said || !m_over || !SetNamedPipeHandleState(m_pipe.get(), &mode, nullptr, nullptr) || !Say(Part::Start, request.Write()))
        return Fail(ErrorText(L"shell", GetLastError()));
    return {};
}

std::string Remote::Hear() {
    std::string part(kLongestPart + 1, '\0');
    OVERLAPPED request{};
    request.hEvent = m_heard.get();
    part.resize(Finish(ReadFile(m_pipe.get(), part.data(), static_cast<DWORD>(part.size()), nullptr, &request), request));
    return part;
}

bool Remote::Say(Part kind, std::string_view text) {
    std::string part(1, static_cast<char>(kind));
    part.append(text);
    OVERLAPPED request{};
    request.hEvent = m_said.get();
    return Finish(WriteFile(m_pipe.get(), part.data(), static_cast<DWORD>(part.size()), nullptr, &request), request) == part.size();
}

DWORD Remote::Finish(BOOL started, OVERLAPPED& request) const {
    DWORD bytes = 0;
    if (!started && GetLastError() != ERROR_IO_PENDING) return 0;
    const HANDLE events[]{m_over.get(), request.hEvent};
    if (WaitForMultipleObjects(static_cast<DWORD>(std::size(events)), events, FALSE, INFINITE) == WAIT_OBJECT_0) CancelIoEx(m_pipe.get(), &request);
    return GetOverlappedResult(m_pipe.get(), &request, &bytes, TRUE) ? bytes : 0;
}

Result<Answer> RunInMac(const StartRequest& request, const Dialogue& dialogue, std::stop_token stop) {
    Remote remote;
    if (auto opened = remote.Open(request); !opened) return Fail(opened.error());
    std::atomic<bool> over = false;
    const auto write = [&](std::string_view bytes) {
        for (; !bytes.empty(); bytes.remove_prefix(std::min(bytes.size(), kLongestPart)))
            if (over || stop.stop_requested() || !remote.Say(Part::Input, bytes.substr(0, kLongestPart))) return false;
        return true;
    };
    if (!dialogue.input) (void)remote.Say(Part::InputEnd);
    // The answers of `line` come after the input: a program that asks has read it all.
    std::jthread writer;
    if (dialogue.input) writer = std::jthread([&] { dialogue.input(write); });
    const std::stop_callback cancel(stop, [&] { remote.Cancel(); });
    const ScopeExit end([&] {
        over = true;
        remote.Cancel();
    });
    Answer answer;
    std::string line;
    for (std::string part; !stop.stop_requested() && !(part = remote.Hear()).empty();) {
        const std::string_view rest = std::string_view(part).substr(1);
        switch (static_cast<Part>(part[0])) {
        case Part::Output:
            if (!dialogue.line) {
                answer.out += rest;
                break;
            }
            for (const char c : rest) {
                if (c != '\n') {
                    line += c;
                    continue;
                }
                if (const std::string reply = dialogue.line(std::exchange(line, {})); !reply.empty()) {
                    if (writer.joinable()) writer.join();
                    write(reply);
                }
            }
            break;
        case Part::Error: answer.error += rest; break;
        case Part::Exit: answer.code = std::atoi(std::string(rest).c_str()); return answer;
        case Part::Failure: return Fail(FromUtf8(rest));
        default: break;
        }
    }
    return Fail(Text::Get(stop.stop_requested() ? IDS_CANCELED : IDS_NO_AGENT));
}

std::wstring ScriptLine(std::wstring_view interpreter, std::string_view script, std::initializer_list<std::wstring_view> parameters) {
    std::wstring line = L"exec " + std::wstring(interpreter) + L" " + Quote(FromUtf8(script));
    for (const std::wstring_view parameter : parameters) line += L" " + Quote(parameter);
    return line;
}

}  // namespace WM::Guest
