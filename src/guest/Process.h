// WSmacOS © 2026 Marek Wesołowski - wesmar
// A program in macOS, started by its agent, with its input and output as streams.
#pragma once
#include "guest/AgentDevice.h"
#include "guest/SocketDevice.h"
#include <memory>
#include <string>
#include <vector>

namespace WM::Guest {

struct Size {
    std::uint16_t columns = 0, rows = 0;
};

struct Command {
    std::vector<std::wstring> words;  // the program first, with its full path
    std::vector<std::wstring> environment;  // NAME=value
    std::optional<Size> terminal;  // with one of this size; everything goes through `out` then, both ways
};

// As a parameter for the shell.
[[nodiscard]] std::wstring Quote(std::wstring_view text);

class Process {
public:
    static Result<Process> Start(AgentDevice& agent, SocketDevice& sockets, const Command& command);

    // Where its input goes.
    [[nodiscard]] Stream& in() const { return m_in ? *m_in : *m_out; }
    [[nodiscard]] Stream& out() const { return *m_out; }
    [[nodiscard]] Stream* err() const { return m_err.get(); }  // nullptr with a terminal

    void Resize(Size size) const;
    void HangUp() const;
    // Once its streams have ended. 128 and more: the signal that ended it.
    [[nodiscard]] Result<std::uint32_t> ExitCode() const;

private:
    explicit Process(AgentDevice& agent) : m_agent(&agent) {}
    static Result<Process> StartShort(AgentDevice& agent, SocketDevice& sockets, const Command& command);
    static Result<std::wstring> Keep(AgentDevice& agent, SocketDevice& sockets, std::string_view bytes);

    AgentDevice* m_agent;
    std::uint64_t m_id = 0;
    std::unique_ptr<Stream> m_in, m_out, m_err;
};

}  // namespace WM::Guest
