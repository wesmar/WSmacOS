// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "virtio/VirtioDevice.h"
#include <cstring>

namespace WM::Virtio {
namespace {

// The common configuration (virtio 1.2, 4.1.4.3). Fields of 16 bits share a word.
constexpr UINT64 kOfferedSelect = 0x00, kOffered = 0x04, kAcceptedSelect = 0x08, kAccepted = 0x0C, kQueues = 0x10, kStatus = 0x14, kQueueSelect = 0x16,
                 kQueueSize = 0x18, kQueueVector = 0x1A, kQueueEnable = 0x1C, kQueueNotify = 0x1E, kDescriptors = 0x20, kAvailable = 0x28, kUsed = 0x30;
constexpr UINT64 kInterruptStatus = 0x40, kSettings = 0x100, kNotify = 0x200, kNotifyEnd = 0x300;

constexpr UINT32 kNoVectors = Queue::kNoVector;  // changes of the configuration are never announced

}  // namespace

void VirtioDevice::Clear() {
    const auto guard = work();
    Dropped();
    for (Queue& queue : m_queues) queue = {};
    m_features = {};
    m_offered = m_accepted = 0;
    m_selected = 0;
    m_interrupt = 0;
    m_status = 0;
}

// A notification that comes to us as a write stops the CPU of the guest until we have taken it. With a
// doorbell Hyper-V sets the event itself, and the guest goes on at once.
void VirtioDevice::MemoryChanged(bool on) {
    constexpr UINT64 kAny = HDV_DOORBELL_FLAG_TRIGGER_SIZE_ANY | static_cast<UINT64>(HDV_DOORBELL_FLAG_TRIGGER_ANY_VALUE);
    m_direct.resize(m_queues.size());
    for (UINT16 i = 0; i < m_direct.size(); ++i) {
        const UINT64 offset = kNotify + 4ull * i;
        if (on && !m_direct[i] && Bell(i)) m_direct[i] = Took(HdvRegisterDoorbell(handle(), HDV_PCI_BAR0, offset, 0, kAny, Bell(i)), L"doorbells");
        else if (!on && m_direct[i]) m_direct[i] = FAILED(HdvUnregisterDoorbell(handle(), HDV_PCI_BAR0, offset, 0, kAny));
    }
}

void VirtioDevice::Reset() {
    m_direct.clear();  // they went with the machine
    Clear();
}

void VirtioDevice::Announce(UINT16 index) {
    const Queue& queue = m_queues[index];
    if (queue.broken()) m_status |= kNeedsReset;
    if (!queue.Listens(memory())) return;
    m_interrupt |= 1;
    if (queue.vector == 0) Interrupt();
}

UINT32 VirtioDevice::ReadRegister(UINT64 offset, bool) {
    if (offset == kInterruptStatus) return m_interrupt.exchange(0);
    if (offset >= kSettings && offset < kNotify) return ReadSettings(offset - kSettings);
    const auto guard = work();
    Queue none;
    none.size = 0;  // how a queue that does not exist reads
    const Queue& queue = m_selected < m_queues.size() ? m_queues[m_selected] : none;
    switch (offset) {
    case kOfferedSelect: return m_offered;
    case kOffered: return m_offered < m_offers.size() ? m_offers[m_offered] : 0;
    case kAcceptedSelect: return m_accepted;
    case kAccepted: return m_accepted < m_features.size() ? m_features[m_accepted] : 0;
    case kQueues: return kNoVectors | static_cast<UINT32>(m_queues.size()) << 16;
    case kStatus: return m_status | static_cast<UINT32>(m_selected) << 16;
    case kQueueSize: return queue.size | static_cast<UINT32>(queue.vector) << 16;
    case kQueueEnable: return (queue.enabled ? 1u : 0u) | static_cast<UINT32>(m_selected) << 16;  // a queue has the notification of its number
    case kDescriptors: return static_cast<UINT32>(queue.descriptors);
    case kDescriptors + 4: return static_cast<UINT32>(queue.descriptors >> 32);
    case kAvailable: return static_cast<UINT32>(queue.available);
    case kAvailable + 4: return static_cast<UINT32>(queue.available >> 32);
    case kUsed: return static_cast<UINT32>(queue.used);
    case kUsed + 4: return static_cast<UINT32>(queue.used >> 32);
    default: return 0;
    }
}

void VirtioDevice::WritePart(UINT64 offset, const BYTE* value, UINT64 length) {
    UINT32 word = 0;
    if (length == 8 && offset % 4 == 0) {
        std::memcpy(&word, value, sizeof word);
        WriteRegister(offset, word);
        std::memcpy(&word, value + 4, sizeof word);
        WriteRegister(offset + 4, word);
    } else if (length <= 2) {
        std::memcpy(&word, value, static_cast<std::size_t>(length));
        WriteRegister(offset, word);
    }
}

void VirtioDevice::WriteRegister(UINT64 offset, UINT32 value) {
    if (offset >= kNotify && offset < kNotifyEnd) {
        if (const UINT64 index = (offset - kNotify) / 4; index < m_queues.size())
            if (const HANDLE bell = Bell(static_cast<UINT16>(index))) SetEvent(bell);
        return;
    }
    if (offset == kStatus) return SetStatus(value & 0xFF);
    const auto guard = work();
    switch (offset) {
    case kOfferedSelect: m_offered = value; break;
    case kAcceptedSelect: m_accepted = value; break;
    case kAccepted:
        if (m_accepted < m_features.size() && !(m_status & kFeaturesOk)) m_features[m_accepted] = value;
        break;
    case kQueueSelect: m_selected = static_cast<UINT16>(value); break;
    default: SetQueue(offset, value);
    }
}

void VirtioDevice::SetStatus(UINT32 status) {
    if (status == 0) return Clear();
    const auto guard = work();
    // A driver from before virtio 1.0, or one that wants what was not offered, finds the bit missing.
    if (m_features[0] & ~m_offers[0] || m_features[1] != m_offers[1]) status &= ~kFeaturesOk;
    m_status = status | (m_status & kNeedsReset);
}

void VirtioDevice::SetQueue(UINT64 offset, UINT32 value) {
    if (m_selected >= m_queues.size()) return;
    Queue& queue = m_queues[m_selected];
    if (offset == kQueueVector) {
        queue.vector = value == 0 ? 0 : Queue::kNoVector;  // there is one vector
        return;
    }
    if (queue.enabled) return;
    switch (offset) {
    case kQueueSize:
        if (value && value <= Queue::kMaxSize && !(value & (value - 1))) queue.size = static_cast<UINT16>(value);
        break;
    case kQueueEnable: queue.enabled = value == 1; break;
    case kDescriptors: case kDescriptors + 4: Pci::SetHalf(queue.descriptors, offset != kDescriptors, value); break;
    case kAvailable: case kAvailable + 4: Pci::SetHalf(queue.available, offset != kAvailable, value); break;
    case kUsed: case kUsed + 4: Pci::SetHalf(queue.used, offset != kUsed, value); break;
    default: break;
    }
}

}  // namespace WM::Virtio
