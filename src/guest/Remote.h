// WSmacOS © 2026 Marek Wesołowski - wesmar
// Programs of macOS for any process of this Windows session: the other end of the pipe that Commands serves in the
// process of the machine.
#pragma once
#include "guest/Commands.h"
#include "support/Common.h"
#include "support/Handle.h"
#include <functional>
#include <initializer_list>
#include <stop_token>
#include <string>
#include <string_view>

namespace WM::Guest {

// Whether a machine is there to ask.
[[nodiscard]] bool MachineListens();

// One program. Read by one thread, written by another.
class Remote {
public:
    // Fails when no machine runs.
    Result<> Open(const StartRequest& request);
    // The next message; empty when the machine is gone, or after Cancel.
    std::string Hear();
    bool Say(Part kind, std::string_view text = {});
    // Ends both for good, from any thread.
    void Cancel() const { SetEvent(m_over.get()); }

private:
    DWORD Finish(BOOL started, OVERLAPPED& request) const;

    FileHandle m_pipe;
    KernelHandle m_heard, m_said, m_over;
};

struct Answer {
    int code = 0;
    std::string out, error;
};

struct Dialogue {
    // Writes the input of the program, on a thread of its own. False from `write`: nobody reads any more.
    std::function<void(const std::function<bool(std::string_view)>& write)> input;
    // Gets each line of the output instead of Answer::out. What it returns goes to the input.
    std::function<std::string(std::string_view line)> line;
};

// Runs a line of the shell in macOS to its end.
Result<Answer> RunInMac(const StartRequest& request, const Dialogue& dialogue = {}, std::stop_token stop = {});

// The script as one line for the shell, with its parameters.
std::wstring ScriptLine(std::wstring_view interpreter, std::string_view script, std::initializer_list<std::wstring_view> parameters);

}  // namespace WM::Guest
