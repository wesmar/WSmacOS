// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "vmm/Panic.h"
#include <algorithm>

namespace WM::Vmm {
namespace {

// The same in HyperVControllerPanic.cpp of the driver.
constexpr std::uint64_t kMark = 0x43'69'6E'61'50'61'6D'57;  // "WmaPaniC"
enum Parameter { kMarkPlace, kNotice, kText, kCount };

constexpr std::size_t kMost = 128 * 1024;  // the kernel has less room than that

}  // namespace

std::string ReadPanic(const Pci::GuestMemory& memory, std::span<const std::uint64_t> parameters) {
    if (parameters.size() < kCount || parameters[kMarkPlace] != kMark) return {};
    std::string text;
    if (const BYTE* const from = memory.At(parameters[kText], kMost)) {
        text.assign(from, std::find(from, from + kMost, BYTE{0}));
        std::erase_if(text, [](char c) { return static_cast<unsigned char>(c) < ' ' && c != '\n' && c != '\t'; });
    }
    if (BYTE* const notice = memory.At(parameters[kNotice], sizeof(LONG))) InterlockedExchange(reinterpret_cast<volatile LONG*>(notice), 1);
    return text;
}

}  // namespace WM::Vmm
