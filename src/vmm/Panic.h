// WSmacOS © 2026 Marek Wesołowski - wesmar
// Why the kernel of macOS stopped. Our driver for Hyper-V in macOS tells Hyper-V where the text of the kernel lies
// and waits, so that it can be read here, complete. macOS itself keeps less than 9 KB of it for its next start.
#pragma once
#include "support/Common.h"
#include "pci/GuestMemory.h"
#include <cstdint>
#include <span>
#include <string>

namespace WM::Vmm {

// `parameters`: what the driver gave Hyper-V. Empty: it was not our driver, or the memory is gone.
[[nodiscard]] std::string ReadPanic(const Pci::GuestMemory& memory, std::span<const std::uint64_t> parameters);

}  // namespace WM::Vmm
