// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "virtio/Queue.h"

namespace WM::Virtio {
namespace {

struct Descriptor {
    UINT64 address;
    UINT32 length;
    UINT16 flags, next;
};
static_assert(sizeof(Descriptor) == 16);
constexpr UINT16 kNext = 1, kAnswer = 2, kIndirect = 4;

struct Used {
    UINT32 head, length;
};

constexpr UINT16 kNoInterrupt = 1;  // flags of the available ring
constexpr UINT64 kIndex = 2, kRing = 4;

}  // namespace

std::optional<Chain> Queue::Break() {
    m_broken = true;
    return std::nullopt;
}

std::optional<Chain> Queue::Take(const Memory& memory) {
    if (!enabled || m_broken) return std::nullopt;
    UINT16 index = 0;
    if (!memory.Read(available + kIndex, &index, sizeof index)) return Break();
    if (index == m_taken) return std::nullopt;
    if (static_cast<UINT16>(index - m_taken) > size) return Break();

    Chain chain;
    if (!memory.Read(available + kRing + 2ull * (m_taken % size), &chain.head, sizeof chain.head)) return Break();
    UINT64 table = descriptors;
    UINT32 entries = size, at = chain.head;
    for (UINT32 left = entries;; --left) {
        Descriptor part{};
        if (at >= entries || !left || !memory.Read(table + sizeof part * at, &part, sizeof part)) return Break();
        if (part.flags & kIndirect) {  // the request has a table of its own; Apple's drivers do that always
            if (table != descriptors || at != chain.head || part.flags & kNext || part.length < sizeof part || part.length % sizeof part ||
                part.length / sizeof part > size)
                return Break();
            table = part.address;
            entries = part.length / sizeof part;
            left = entries + 1;
            at = 0;
            continue;
        }
        (part.flags & kAnswer ? chain.answer : chain.request).push_back({part.address, part.length});
        if (!(part.flags & kNext)) break;
        at = part.next;
    }
    ++m_taken;
    return chain;
}

bool Queue::Waits(const Memory& memory) const {
    UINT16 index = 0;
    return enabled && !m_broken && memory.Read(available + kIndex, &index, sizeof index) && index != m_taken;
}

void Queue::Give(const Memory& memory, const Chain& chain, UINT32 written) {
    if (!enabled || m_broken) return;
    const Used entry{chain.head, written};
    if (!memory.Write(used + kRing + sizeof entry * (m_given % size), &entry, sizeof entry)) return void(Break());
    // The index goes last: it tells the driver that the entry is there.
    ++m_given;
    if (!memory.Write(used + kIndex, &m_given, sizeof m_given)) Break();
}

bool Queue::Listens(const Memory& memory) const {
    UINT16 flags = 0;
    return enabled && !m_broken && memory.Read(available, &flags, sizeof flags) && !(flags & kNoInterrupt);
}

}  // namespace WM::Virtio
