// WSmacOS © 2026 Marek Wesołowski - wesmar
// The notifications of macOS as notifications of Windows, each under the name and the icon of its application. A click opens
// that application; what the person removes in macOS goes away in Windows, too. While the person sees the desktop of macOS,
// that shows them itself. Their texts are written down nowhere here.
#pragma once
#include "guest/Process.h"
#include "support/Handle.h"
#include <filesystem>
#include <functional>
#include <thread>

namespace WM::Bridges {

class Notices {
public:
    struct Mac {
        Guest::AgentDevice& agent;
        Guest::SocketDevice& sockets;
        std::filesystem::path folder;               // of the machine
        std::filesystem::path helper;               // the program for macOS
        std::function<bool()> seen;                 // whether the person sees the desktop of macOS
        std::function<void(std::wstring app)> open;
    };

    Notices(Mac mac, LogFn log) : m_mac(std::move(mac)), m_log(std::move(log)) {}
    ~Notices();
    Notices(const Notices&) = delete;
    Notices& operator=(const Notices&) = delete;

    Result<> Open();

private:
    void Work();
    Result<> Serve();
    [[nodiscard]] bool Wait(HANDLE event) const;  // false: it is over

    Mac m_mac;
    LogFn m_log;
    KernelHandle m_end;
    std::jthread m_thread;
};

}  // namespace WM::Bridges
