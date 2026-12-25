// WSmacOS © 2026 Marek Wesołowski - wesmar
// How a device of ours reads and writes the memory of the machine. The addresses come from the guest,
// which is not trusted: what is not memory fails.
#pragma once
#include "pci/GuestMemory.h"
#include <span>

namespace WM::Pci {

// The physical memory of the machine, as one of its devices sees it: every access comes after the ones
// before it, for the guest too. Through Hyper-V where the memory is not mapped.
class Memory {
public:
    Memory(HDV_DEVICE device, const GuestMemory& mapped) noexcept : m_device(device), m_mapped(mapped) {}
    bool Read(UINT64 address, void* to, UINT32 size) const;
    bool Write(UINT64 address, const void* from, UINT32 size) const;

private:
    HDV_DEVICE m_device;
    const GuestMemory& m_mapped;
};

struct Piece {
    UINT64 address;
    UINT32 length;
};

[[nodiscard]] UINT64 Length(std::span<const Piece> pieces);
// `size` bytes from `offset` on. False when there are fewer, or the guest has no memory there.
[[nodiscard]] bool Read(const Memory& memory, std::span<const Piece> pieces, UINT64 offset, void* to, UINT32 size);
[[nodiscard]] bool Write(const Memory& memory, std::span<const Piece> pieces, UINT64 offset, const void* from, UINT32 size);

}  // namespace WM::Pci
