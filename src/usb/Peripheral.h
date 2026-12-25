// WSmacOS © 2026 Marek Wesołowski - wesmar
// What can be plugged into the USB controller of the machine: a device that we make up, or a real one.
#pragma once
#include "pci/Memory.h"
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

namespace WM::Usb {

enum class Speed : UINT32 { Full = 1, Low = 2, High = 3, Super = 4 };  // the numbers of xHCI

// How a transfer ended, in the completion codes of xHCI. Fewer bytes than asked for are still Good.
enum class End : BYTE { Good = 1, Broken = 4, Stalled = 6, Stopped = 26 };

struct Setup {  // the request of a control transfer (USB 2.0, 9.3)
    BYTE type, request;
    UINT16 value, index, length;

    [[nodiscard]] bool in() const noexcept { return (type & 0x80) != 0; }
};
static_assert(sizeof(Setup) == 8);

// The transfers that have ended, for the controller to tell the guest.
struct Ended {
    struct One {
        std::uint64_t number;
        BYTE slot, endpoint;  // of the controller
        End end;
        UINT32 bytes;
    };
    std::mutex lock;
    std::vector<One> all;
    HANDLE event = nullptr;
};

// One transfer of the guest. Its memory belongs to it until it is finished.
class Transfer {
public:
    Transfer(const Pci::Memory& memory, std::shared_ptr<Ended> ended, std::uint64_t number, BYTE slot, BYTE index)
        : m_memory(memory), m_ended(std::move(ended)), m_number(number), m_slot(slot), m_index(index) {}

    BYTE endpoint = 0;  // its address, with the direction in bit 7; 0: a control transfer
    Setup setup{};
    std::vector<Pci::Piece> pieces;
    UINT32 length = 0;

    [[nodiscard]] bool Read(UINT64 offset, void* to, UINT32 size) const { return Pci::Read(m_memory, pieces, offset, to, size); }
    [[nodiscard]] bool Write(UINT64 offset, const void* from, UINT32 size) const { return Pci::Write(m_memory, pieces, offset, from, size); }
    // Once, by any thread.
    void Finish(End end, UINT32 bytes) const {
        const std::scoped_lock guard(m_ended->lock);
        m_ended->all.push_back({m_number, m_slot, m_index, end, bytes});
        if (m_ended->event) SetEvent(m_ended->event);
    }
    [[nodiscard]] std::uint64_t number() const noexcept { return m_number; }

private:
    const Pci::Memory m_memory;
    const std::shared_ptr<Ended> m_ended;
    const std::uint64_t m_number;
    const BYTE m_slot, m_index;
};

class Peripheral {
public:
    virtual ~Peripheral() = default;

    [[nodiscard]] virtual Speed speed() const noexcept = 0;
    // Takes a transfer and does not wait. It may be finished before this returns; those of one endpoint
    // are finished in the order they came.
    virtual void Start(std::shared_ptr<const Transfer> transfer) = 0;
    // Forgets the transfers of an endpoint: once this has returned, nobody touches their memory.
    virtual void Abort(BYTE endpoint) = 0;
    // The guest reset the port: back to the state after plugging in, without a configuration.
    virtual void Reset() = 0;
};

}  // namespace WM::Usb
