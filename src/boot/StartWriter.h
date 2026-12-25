// WSmacOS © 2026 Marek Wesołowski - wesmar
// Writes the file that WSBoot.efi starts macOS from, see StartFile.h.
#pragma once
#include "boot/Smbios.h"
#include "boot/StartFile.h"
#include "support/Common.h"
#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace WM::Boot {

struct StartSettings {
    std::string commandLine;            // of the kernel
    std::string volume;                 // the UUID of the volume, or
    bool group = true;                  // of the volume group whose system is to be started
    std::string snapshot;               // the name of the sealed snapshot of the system; empty: there is none
    std::uint64_t memory = 0;           // bytes
    std::uint32_t processors = 0;
    std::uint32_t protection = 0;       // what System Integrity Protection allows (CSR_ALLOW_*)
    bool base = false;                  // Recovery or an installer: it allows everything, and may be changed
    Mac mac;
    std::vector<std::span<const std::uint8_t>> tables;          // more ACPI tables
    std::span<const std::uint8_t> rootHash, manifest;           // the seal of the system, as it lies in Preboot
    std::uint32_t usual = 0;  // these: see StartFile.h
    bool once = false;
    bool bluetooth = false;  // an adapter on USB; without one macOS must not look for it
    std::uint64_t diskBytes = 0;
    std::array<std::uint8_t, 16> diskPlace{};
    std::vector<DiskPiece> diskPieces;
};

// `collection`: with our kexts (AddKexts) and fitted to Hyper-V.
Result<std::vector<std::uint8_t>> WriteStartFile(std::span<const std::uint8_t> collection, const StartSettings& settings);

}  // namespace WM::Boot
