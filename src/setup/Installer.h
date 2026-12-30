// WSmacOS © 2026 Marek Wesołowski - wesmar
// From an empty folder to a macOS that is ready to use, with nobody at the keyboard: loads macOS from
// Apple, makes the disks, lets Apple's installer work in the virtual machine and adds the user.
#pragma once
#include "setup/Identity.h"
#include "support/Common.h"
#include "vmm/Machine.h"
#include <Windows.h>
#include <cstdint>
#include <filesystem>
#include <string>

namespace WM::Setup {

inline constexpr std::size_t kShortestPassword = 4;  // that macOS takes

struct Wanted {
    std::filesystem::path folder;  // of the machine
    std::filesystem::path library;  // of the graphics
    std::wstring card;  // see Vmm::Settings
    std::uint64_t diskBytes = 256ull << 30;
    std::uint32_t memoryMb = 8192, processors = 4;
    std::wstring user, fullName, password;  // of macOS
    bool autoLogin = true;
    Numbers numbers;           // of a Mac of the person; the others are made
    bool window = false;       // shows the picture of the machine meanwhile
    decltype(Vmm::Settings::ask) ask;  // before it is broken off because the person closed that window
    bool keepFiles = false;    // Apple's 19 GB stay for another installation
};

enum class Stage { Download, Disks, Prepare, Install, Finish };

[[nodiscard]] std::wstring NameOf(Stage stage);

struct Progress {
    Stage stage = Stage::Download;
    double part = 0;            // of the whole installation, 0 to 1
    std::wstring detail;        // how much is loaded, or how long it takes
};
using ProgressFn = std::function<void(const Progress&)>;

// The user name macOS takes: short, without capitals, spaces and accents. Empty when nothing is left.
[[nodiscard]] std::wstring UserName(std::wstring_view name);

// Goes on where an earlier attempt stopped. Each request to turn the machine off ends it.
Result<> Install(const Wanted& wanted, const Vmm::Requests& requests, const ProgressFn& progress, const LogFn& log);

}  // namespace WM::Setup
