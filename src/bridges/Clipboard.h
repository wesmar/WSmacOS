// WSmacOS © 2026 Marek Wesołowski - wesmar
// One clipboard for Windows and macOS: text, pictures and files. Nothing is asked again and again: what was
// copied in Windows goes to macOS when the person turns to our window, and what was copied in macOS
// comes back when the person turns away from it. macOS starts with what is on the clipboard of Windows.
//
// Files of Windows stay where they are: macOS reads them there when they are pasted (share/FolderDevice.h). Files of macOS
// come into a folder of ours, small ones at once. Large ones are left where they are, when Windows sees them there: on the
// drive with the files of macOS. Otherwise they come when a program of Windows wants them, and it waits meanwhile.
#pragma once
#include "guest/Process.h"
#include "support/Json.h"
#include <Windows.h>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace WM::Bridges {

struct Copied {
    std::optional<std::wstring> text;  // lines end with \n
    std::string png;                   // empty: no picture
    std::vector<std::wstring> files;   // with their full paths
    bool secret = false;               // a password: managers of the clipboard shall not keep it
};

class Clipboard {
public:
    struct Files {
        std::function<std::vector<std::wstring>(const std::vector<std::wstring>&)> offer;  // files of Windows; their paths in macOS
        std::filesystem::path room;  // where files of macOS come to
        std::wstring roomInMac;      // empty: they do not come
        std::function<std::wstring(std::wstring_view)> find;  // where Windows sees a file of macOS already; empty: nowhere
    };

    Clipboard(Guest::AgentDevice& agent, Guest::SocketDevice& sockets, Files files, LogFn log) : m_agent(agent), m_sockets(sockets), m_files(std::move(files)), m_log(std::move(log)) {}
    ~Clipboard();
    Clipboard(const Clipboard&) = delete;
    Clipboard& operator=(const Clipboard&) = delete;

    // Where files of macOS come to in Windows.
    static std::filesystem::path Room();

    Result<> Open();

private:
    void Work();
    void Turned(bool here);
    void LoggedIn();
    void ToMac();
    void ToWindows();
    void Tell(std::wstring_view what) const;
    // Files of macOS: the program that copies them, then what Windows gets for them.
    void Fetch(bool all);
    std::vector<std::wstring> Fetched();
    [[nodiscard]] std::vector<std::wstring> InPlace() const;  // empty: not all of them are to be seen
    void Render();
    // The helper in macOS, which runs as the user who is logged in. One question, one answer.
    std::optional<Json::Value> Ask(const Json::Object& question);
    bool Begin();
    std::optional<std::string> Line();

    static LRESULT CALLBACK Heard(HWND window, UINT message, WPARAM first, LPARAM second);

    Guest::AgentDevice& m_agent;
    Guest::SocketDevice& m_sockets;
    Files m_files;
    std::string m_copied;                    // the paths of the files of macOS that are on the clipboard of Windows, each with a zero byte
    bool m_rendering = false;
    std::optional<Guest::Process> m_copier;  // of them
    std::uint64_t m_folder = 0;              // the number of the folder in m_files.room that they come to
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
