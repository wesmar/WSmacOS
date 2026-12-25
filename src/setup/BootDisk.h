// WSmacOS © 2026 Marek Wesołowski - wesmar
// The disk that the virtual machine starts from, made anew before every start: our boot loader, and the file that it
// starts macOS with. The kernel is taken from the disk of macOS and prepared here, on Windows. When macOS wants
// something else than its usual start - an update of itself, Recovery - the boot loader says so in a report on this
// disk and restarts the machine, and the next disk is made for that.
#pragma once
#include "setup/Bootable.h"
#include "setup/Identity.h"
#include <mutex>

namespace WM::Setup {

class BootDisk {
public:
    struct Machine {
        std::filesystem::path folder;
        std::filesystem::path system;  // the disk of macOS
        std::uint32_t memoryMb = 0, processors = 0;
    };
    BootDisk(Machine machine, Identity identity);

    // `recovery`: Recovery instead of what macOS wants, for one start.
    Result<> Make(bool recovery = false);
    // Starts Apple's installer: `image` is its Recovery, BaseSystem.dmg.
    Result<> MakeForInstallation(const std::filesystem::path& image);

    // Whether a start that stays silent should be tried again.
    [[nodiscard]] bool uncertain() const;
    // Whether macOS was prepared for the Bluetooth of Windows: then it must have it until it is turned off.
    [[nodiscard]] bool bluetooth() const;
    // Whether the kernel that was prepared last writes its messages to the serial port. The start before failed
    // without a word, and the next one shall say why.
    [[nodiscard]] bool talks() const;
    // macOS has started.
    void Greeted();
    // Whether the boot loader only asked for another start file.
    [[nodiscard]] bool asked() const;
    // Why the boot loader could not start macOS. Empty: it did.
    [[nodiscard]] std::wstring trouble() const;

private:
    struct State {
        std::string usual;           // the NVRAM value of the usual start, in hexadecimal digits
        std::string version;         // of macOS, for people (Store::version)
        std::uint64_t program = 0;   // the version that made the last attempt
        std::uint64_t failures = 0;  // one after the other
        bool trying = false;         // started, and macOS has not answered yet
    };
    [[nodiscard]] State Load() const;
    void Try(State& state);
    Result<> Save(const State& state) const;
    Result<> Write(Bootable&& what, std::span<const std::uint8_t> usual, bool once) const;
    Result<> WriteQuestion() const;

    Machine m_machine;
    Identity m_identity;
    std::filesystem::path m_disk, m_state, m_tree;
    mutable std::mutex m_lock;  // of the files, and of what follows
    bool m_talks = false, m_bluetooth = false;
};

}  // namespace WM::Setup
