// WSmacOS © 2026 Marek Wesołowski - wesmar
// One clipboard for Windows and macOS: text and pictures. Nothing is asked again and again: what was
// copied in Windows goes to macOS when the person turns to our window, and what was copied in macOS
// comes back when the person turns away from it. macOS starts with what is on the clipboard of Windows.
#pragma once
#include "guest/Process.h"
#include "support/Json.h"
#include <Windows.h>
#include <optional>
#include <string>
#include <thread>

namespace WM::Bridges {

struct Copied {
    std::optional<std::wstring> text;  // lines end with \n
    std::string png;                   // empty: no picture
    bool secret = false;               // a password: managers of the clipboard shall not keep it
};

class Clipboard {
public:
    Clipboard(Guest::AgentDevice& agent, Guest::SocketDevice& sockets, LogFn log) : m_agent(agent), m_sockets(sockets), m_log(std::move(log)) {}
    ~Clipboard();
    Clipboard(const Clipboard&) = delete;
    Clipboard& operator=(const Clipboard&) = delete;

    Result<> Open();

private:
    void Work();
    void Turned(bool here);
    void LoggedIn();
    void ToMac();
    void ToWindows();
    void Tell(std::wstring_view what) const;
    // The helper in macOS, which runs as the user who is logged in. One question, one answer.
    std::optional<Json::Value> Ask(const Json::Object& question);
    bool Begin();
    std::optional<std::string> Line();

    static LRESULT CALLBACK Heard(HWND window, UINT message, WPARAM first, LPARAM second);

    Guest::AgentDevice& m_agent;
    Guest::SocketDevice& m_sockets;
    LogFn m_log;  // only what did not arrive, and whose fault that was; never the contents
    KernelHandle m_end;
    std::optional<Guest::Process> m_login;   // ends when somebody is logged in
    std::optional<Guest::Process> m_helper;
    std::string m_heard;  // of an answer
    HWND m_window = nullptr;      // owns what we put on the clipboard of Windows
    DWORD m_ours = 0;             // the number of the clipboard's contents that macOS has too
    std::uint64_t m_theirs = 0;   // the same, of macOS
    std::jthread m_thread;
};

}  // namespace WM::Bridges
