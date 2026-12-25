// WSmacOS © 2026 Marek Wesołowski - wesmar
// Console output for the command line.
//
//  * stdout / stderr redirected to a file or a pipe (`> log.txt`, `| findstr`, ssh without a terminal): written there as
//    UTF-8;
//  * otherwise the console the program was started in (cmd, PowerShell, Windows Terminal, an ssh session with a terminal),
//    written with WriteConsoleW;
//  * started without any (a shortcut with arguments): a console of its own, open until a key is pressed; or none, when
//    the command shows what it has to say in a window (`own` = false).
//
// A console stands still while somebody marks text in it, and a pipe while its reader is busy. A virtual machine must not
// wait for that, so a thread of its own does the writing. Every function may be called from any thread.
#pragma once
#include "support/Common.h"
#include "support/Handle.h"
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>

namespace WM::Cli {

class Console {
public:
    explicit Console(bool own = true);
    ~Console();
    Console(const Console&) = delete;
    Console& operator=(const Console&) = delete;

    void Out(std::wstring_view text);  // stdout
    void Err(std::wstring_view text);  // stderr
    void Line(std::wstring_view text = {}) { Out(std::wstring(text) + L"\n"); }

    // "[ OK ] text" style status lines on stdout (coloured on a VT console).
    void Status(Level level, std::wstring_view text);

    // Single-line progress bar on stderr, redrawn in place; Status() keeps it below new lines.
    void Progress(std::wstring_view label, double fraction, std::wstring_view detail);
    void EndProgress();  // keeps the last bar, moves to a new line
    void set_progress_enabled(bool enabled) { m_progressEnabled = enabled; }

    // Somebody can read it.
    [[nodiscard]] bool heard() const noexcept { return m_out.handle && !m_own; }
    [[nodiscard]] bool color() const noexcept { return m_vt; }
    // The width of the console window stdout writes to; 0 when stdout is a file or a pipe.
    [[nodiscard]] int Columns() const;

private:
    struct Stream {
        HANDLE handle = nullptr;  // not owned (std handle or m_conout)
        bool console = false;
    };
    struct Piece {
        Stream stream;
        std::wstring text;
    };
    void Write(const Stream& s, std::wstring_view text);
    void Print();  // what the thread does
    bool Behind();
    void ClearProgressLine();
    void EndBar();
    int Width() const;

    Stream m_out, m_err, m_bar;  // m_bar: where progress bars go
    FileHandle m_conout;  // CONOUT$, unless both streams are redirected
    bool m_own = false;   // nobody else is in this console: it waits for a key at the end
    bool m_vt = false;
    bool m_progressEnabled = true;
    bool m_progressShown = false;
    bool m_progressComplete = false;  // the 100 % line of a step is drawn once
    std::uint64_t m_lastDraw = 0;
    std::wstring m_lastLabel;
    std::mutex m_lock;  // everything above

    std::mutex m_queue;  // everything below
    std::condition_variable m_more;
    std::deque<Piece> m_pieces;
    std::size_t m_waiting = 0;  // characters
    bool m_ending = false;
    std::thread m_printer;
};

}  // namespace WM::Cli
