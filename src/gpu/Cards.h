// WSmacOS © 2026 Marek Wesołowski - wesmar
// The graphics cards of this computer, as the graphics library sees them.
#pragma once
#include "support/Common.h"
#include <cstdint>
#include <string>
#include <vector>

namespace WM::Gpu {

struct Card {
    std::wstring id;      // vendor and device, "8086:64a0"
    std::wstring name;
    std::wstring vulkan;  // the version of its driver, "1.4"
    std::vector<std::wstring> lacks;  // of what the library needs; empty: it can be used
    bool chosen = false;     // macOS draws on it
    bool processor = false;  // not a card: a program that draws on the processor
    [[nodiscard]] bool usable() const noexcept { return lacks.empty(); }
};

// Asked in a process of its own: a driver that fails or never answers takes only that along.
// An empty list: Windows has no driver for Vulkan.
Result<std::vector<Card>> Cards();

// What that process does: a line for each card, its fields parted by tabs. `library` is a full path.
Result<std::string> DescribeCards(const std::wstring& library);

// From now on the library of this process draws on this card, if it is there. Empty: it chooses itself.
void Choose(const std::wstring& id);

// Megabytes of memory that only this card has; empty: the card that has the most, which the library takes too. A card in a processor
// has hardly any, and its pictures lie in the memory of Windows. 0: it is not there.
std::uint64_t OwnMemoryMb(const std::wstring& id);

}  // namespace WM::Gpu
