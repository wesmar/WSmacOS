// WSmacOS © 2026 Marek Wesołowski - wesmar
// What the guest writes to its first serial port, saved to a file or in our log: with the boot argument
// "serial=3" that is the log of the macOS kernel, also of one that never gets to a picture.
#pragma once
#include "support/Common.h"
#include "support/PipeServer.h"
#include <mutex>
#include <string>
#include <thread>

namespace WM::Vmm {

class SerialLog {
public:
    SerialLog() = default;
    ~SerialLog() { m_server.End(); }  // the thread's destructor joins
    SerialLog(const SerialLog&) = delete;
    SerialLog& operator=(const SerialLog&) = delete;

    // The file starts empty; without one the lines go to `log`. The pipe serves one machine after the other.
    Result<> Open(const std::wstring& file, LogFn log);

    // For the machine's configuration; empty: there is no log.
    [[nodiscard]] const std::wstring& pipe() const noexcept { return m_name; }

    // Why the kernel stopped, in its own words: the last time it did. Empty: it did not say.
    [[nodiscard]] std::wstring panic() const;

private:
    void Copy();
    void Tell(std::string_view text);

    std::wstring m_name;
    FileHandle m_file;
    LogFn m_log;
    std::string m_line;  // not complete yet
    std::size_t m_lines = 0;
    mutable std::mutex m_lock;  // of what follows
    std::wstring m_panic;
    PipeServer m_server;
    std::jthread m_thread;
};

}  // namespace WM::Vmm
