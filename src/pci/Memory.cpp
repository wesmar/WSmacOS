// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "pci/Memory.h"
#include <algorithm>
#include <atomic>
#include <cstring>

namespace WM::Pci {
namespace {

// The other side may look at any moment: an index of a ring is never seen half written.
void Copy(void* to, const void* from, UINT32 size) {
    std::atomic_thread_fence(std::memory_order_seq_cst);
    if (size == sizeof(UINT16)) *static_cast<volatile UINT16*>(to) = *static_cast<const volatile UINT16*>(from);
    else std::memcpy(to, from, size);
}

// Calls `copy(address, done, size)` for each part of the range that lies in one piece.
template <class Copy>
bool Walk(std::span<const Piece> pieces, UINT64 offset, UINT32 size, Copy&& copy) {
    UINT32 done = 0;
    for (const Piece& piece : pieces) {
        if (done == size) break;
        if (offset >= piece.length) {
            offset -= piece.length;
            continue;
        }
        const UINT32 part = std::min(size - done, piece.length - static_cast<UINT32>(offset));
        if (!copy(piece.address + offset, done, part)) return false;
        done += part;
        offset = 0;
    }
    return done == size;
}

}  // namespace

bool Memory::Read(UINT64 address, void* to, UINT32 size) const {
    if (const BYTE* at = m_mapped.At(address, size)) {
        Copy(to, at, size);
        return true;
    }
    return SUCCEEDED(HdvReadGuestMemory(m_device, address, size, static_cast<BYTE*>(to)));
}

bool Memory::Write(UINT64 address, const void* from, UINT32 size) const {
    if (BYTE* at = m_mapped.At(address, size)) {
        Copy(at, from, size);
        return true;
    }
    return SUCCEEDED(HdvWriteGuestMemory(m_device, address, size, static_cast<const BYTE*>(from)));
}

UINT64 Length(std::span<const Piece> pieces) {
    UINT64 length = 0;
    for (const Piece& piece : pieces) length += piece.length;
    return length;
}

bool Read(const Memory& memory, std::span<const Piece> pieces, UINT64 offset, void* to, UINT32 size) {
    return Walk(pieces, offset, size, [&](UINT64 address, UINT32 done, UINT32 part) { return memory.Read(address, static_cast<BYTE*>(to) + done, part); });
}

bool Write(const Memory& memory, std::span<const Piece> pieces, UINT64 offset, const void* from, UINT32 size) {
    return Walk(
        pieces, offset, size, [&](UINT64 address, UINT32 done, UINT32 part) { return memory.Write(address, static_cast<const BYTE*>(from) + done, part); });
}

}  // namespace WM::Pci
