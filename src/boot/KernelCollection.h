// WSmacOS © 2026 Marek Wesołowski - wesmar
// Prepares the kernel collection of macOS on Windows: our kexts are linked into Apple's own file, so the
// loader in EFI only has to hand the finished file over.
#pragma once
#include "support/Common.h"
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace WM::Boot {

struct Kext {
    std::string name;                   // of its bundle, without ".kext"
    std::vector<std::uint8_t> program;  // Contents/MacOS/<name>
    std::string information;            // Contents/Info.plist
};

// Returns `collection` (BootKernelExtensions.kc of macOS 11 or later for x86-64, unpacked) with the kexts
// added in this order: one that needs another comes after it.
Result<std::vector<std::uint8_t>> AddKexts(std::span<const std::uint8_t> collection, std::span<const Kext> kexts);

}  // namespace WM::Boot
