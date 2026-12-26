// WSmacOS © 2026 Marek Wesołowski - wesmar
// A newer WSmacOS. Each release has a small file with its version (build_msi.ps1 writes it); nothing else is loaded
// unless the person wants the update. Then Setup is loaded, checked and started, which replaces the program and opens
// it again. macOS is not touched.
#pragma once
#include "support/Common.h"
#include "support/Handle.h"
#include <functional>
#include <optional>
#include <stop_token>
#include <string>
#include <thread>

namespace WM::Setup::Update {

// Asks the releases for a newer version; empty: this is the newest one. The answer is remembered.
Result<std::wstring> Ask(std::stop_token stop);
// The newer version found the last time; empty: none.
[[nodiscard]] std::wstring Known();
// Help > Check for updates automatically; on unless the person turned it off.
[[nodiscard]] bool Automatic();
void SetAutomatic(bool on);

// This program was put here by Setup and is signed. Others find the new version at Page().
[[nodiscard]] bool CanInstall();
[[nodiscard]] std::wstring Page();
// Loads the Setup of the newer version and starts it. The caller ends right after that.
Result<> Install(const ProgressFn& progress, const LogFn& log, std::stop_token stop);
// Deletes what Install has loaded, once Setup is through with it.
void Tidy();

// Checks when it is made, then once a day as long as it exists, when there is a network, and when Now is called. Waits for events in
// between.
class Checks {
public:
    // `told`, on another thread: a newer version was found, or what came of Now (`asked`).
    using ToldFn = std::function<void(Result<std::wstring> version, bool asked)>;
    explicit Checks(ToldFn told);
    Checks(const Checks&) = delete;
    Checks& operator=(const Checks&) = delete;
    ~Checks();
    void Now() { SetEvent(m_now.get()); }

private:
    void Work(std::stop_token stop) const;

    ToldFn m_told;
    KernelHandle m_now, m_end;
    std::jthread m_thread;
};

}  // namespace WM::Setup::Update
