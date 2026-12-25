// WSmacOS © 2026 Marek Wesołowski - wesmar
// A virtqueue (virtio 1.2, split ring) in the memory of the guest. The guest is not trusted: every
// index and length is checked, and a queue that makes no sense is broken until the next reset.
#pragma once
#include "pci/Memory.h"
#include <cstdint>
#include <optional>
#include <vector>

namespace WM::Virtio {

using Pci::Length, Pci::Memory, Pci::Piece, Pci::Read, Pci::Write;

// One request of the driver: what the device reads, and where it writes the answer.
struct Chain {
    UINT16 head = 0;
    std::vector<Piece> request, answer;
};

struct Queue {
    static constexpr UINT16 kMaxSize = 256, kNoVector = 0xFFFF;

    // What the driver sets before it enables the queue.
    UINT16 size = kMaxSize, vector = kNoVector;
    bool enabled = false;
    UINT64 descriptors = 0, available = 0, used = 0;

    // The next request, when there is one.
    std::optional<Chain> Take(const Memory& memory);
    [[nodiscard]] bool Waits(const Memory& memory) const;  // whether there is one
    // Gives a request back with the length of its answer.
    void Give(const Memory& memory, const Chain& chain, UINT32 written);
    // Whether the driver wants to be told of what was given back.
    [[nodiscard]] bool Listens(const Memory& memory) const;
    [[nodiscard]] bool broken() const noexcept { return m_broken; }

private:
    std::optional<Chain> Break();

    UINT16 m_taken = 0, m_given = 0;
    bool m_broken = false;
};

}  // namespace WM::Virtio
