// WSmacOS © 2026 Marek Wesołowski - wesmar
// The few places where Apple's kernel expects real Mac hardware and Hyper-V offers something else.
#pragma once
#include "support/Common.h"
#include <cstdint>
#include <span>
#include <string>

namespace WM::Boot {

// Changes a kernel collection (macOS 11 or later for x86-64) in place, for a machine with this many
// virtual processors. `cacheLeaf`: where the processor of this computer describes its caches; nothing else depends on it.
// Fails without a change when a place looks different from what is known. Gives the functions that a macOS can do
// without and that are not there or look different.
Result<std::string> FitToHyperV(std::span<std::uint8_t> collection, unsigned processors, unsigned cacheLeaf);

}  // namespace WM::Boot
