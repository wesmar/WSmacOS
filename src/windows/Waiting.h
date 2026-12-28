// WSmacOS © 2026 Marek Wesołowski - wesmar
// A small window in the place of a program of macOS that has none yet: its icon, its name, and that macOS is on its way. It
// comes a moment after the click and goes when the real window is there. The person may close it, the program comes all the same.
#pragma once
#include "support/Handle.h"
#include <filesystem>
#include <mutex>
#include <set>
#include <string>
#include <thread>

namespace WM::Windows {

class Waiting {
public:
    explicit Waiting(std::filesystem::path machine);
    ~Waiting();
    Waiting(const Waiting&) = delete;
    Waiting& operator=(const Waiting&) = delete;

    // All from any thread, at any time; none of them waits.
    void For(const std::wstring& app);    // by its identifier
    void Over(const std::wstring& app);   // it has a window, or never will
    void OverAll();
    void Ready(bool ready);               // macOS runs, and opens it now

private:
    struct Card;

    void Run();
    void Change(auto&& change);

    const std::filesystem::path m_machine;
    const KernelHandle m_change{CreateEventW(nullptr, FALSE, FALSE, nullptr)};
    std::mutex m_lock;  // of the next three
    std::set<std::wstring> m_apps;
    bool m_ready = false, m_end = false;
    std::thread m_thread;  // there is none before the first one is waited for
};

}  // namespace WM::Windows
