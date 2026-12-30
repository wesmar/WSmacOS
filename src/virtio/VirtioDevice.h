// WSmacOS © 2026 Marek Wesołowski - wesmar
// A virtio 1.2 device on PCI. macOS has drivers of its own for these (AppleVirtIO.kext): a kind of
// device only has to speak its protocol, the guest needs nothing from us.
//
// BAR0: the common configuration, the interrupt status, the configuration of the kind of device and
// one register a queue where the driver says that there is something new.
#pragma once
#include "pci/Device.h"
#include "virtio/Queue.h"
#include <array>
#include <mutex>
#include <vector>

namespace WM::Virtio {

inline constexpr std::array<UINT32, 17> kCapabilities = [] {
    // type and offset of a structure in BAR0; `next` is the place of the capability behind it
    constexpr auto word = [](UINT32 type, UINT32 length, UINT32 next) { return 0x09 | next << 8 | length << 16 | type << 24; };
    constexpr UINT32 at = Pci::kMoreCapabilities;
    return std::array<UINT32, 17>{
        word(1, 16, at + 16), 0, 0x000, 0x40,        // common configuration
        word(3, 16, at + 32), 0, 0x040, 0x04,        // interrupt status
        word(4, 16, at + 48), 0, 0x100, 0x100,       // configuration of the kind of device
        word(2, 20, 0), 0, 0x200, 0x100, 4};         // notifications, 4 bytes a queue
}();

// The PCI identity of a kind of virtio device; `serial` tells our devices apart. Hyper-V takes the number that
// a device has for its interrupts from the second and third part of `instance`, so a second device of the same
// kind needs another `series`, or the machine does not start.
constexpr Pci::Identity Identity(UINT16 kind, UINT8 baseClass, UINT8 subClass, UINT8 serial, UINT16 series = 0x1a00) {
    return {
        .emulator = {0x7d6f3c52, 0x1af4, 0x4b1e, {0x9a, 0x31, 0x57, 0x53, 0x6d, 0x61, 0x63, serial}},
        .instance = {0x7d6f3c52, static_cast<UINT16>(series + kind), static_cast<UINT16>(0x4b20 + kind), {0x9a, 0x31, 0x57, 0x53, 0x6d, 0x61, 0x63, serial}},
        .ids =
            {.VendorID = 0x1AF4,
             .DeviceID = static_cast<UINT16>(0x1040 + kind),
             .RevisionID = 1,
             .ProgIf = 0,
             .SubClass = subClass,
             .BaseClass = baseClass,
             .SubVendorID = 0x1AF4,
             .SubSystemID = static_cast<UINT16>(0x1040 + kind)},
        .bars = {0xFFFFF000u},
        .capabilities = kCapabilities};
}

class VirtioDevice : public Pci::Device {
protected:
    // `features`: of the first 24, which belong to the kind of device.
    VirtioDevice(const Pci::Identity& identity, UINT16 queues, UINT32 features = 0) : Device(identity), m_offers{features | 1u << 28, 1}, m_queues(queues) {}

    // The configuration of the kind of device, a 32-bit word at a time.
    virtual UINT32 ReadSettings(UINT64 offset) = 0;
    // The event that is set when the driver put something into a queue; nullptr when nobody cares.
    [[nodiscard]] virtual HANDLE Bell(UINT16 queue) const = 0;
    // The driver reset the device or the machine is gone: the requests taken so far belong to nobody.
    // Called with the lock of work() held.
    virtual void Dropped() = 0;

    // Held by the worker while it touches a queue or the memory of the guest. A reset waits for it.
    [[nodiscard]] std::unique_lock<std::mutex> work() { return std::unique_lock(m_work); }
    // With the lock held:
    [[nodiscard]] Memory memory() const noexcept { return {handle(), guest()}; }
    [[nodiscard]] Queue& queue(UINT16 index) { return m_queues[index]; }
    [[nodiscard]] bool running() const noexcept { return (m_status & kRunning) != 0; }
    // Tells the driver of what was given back to a queue.
    void Announce(UINT16 index);

private:
    static constexpr UINT32 kFeaturesOk = 8, kRunning = 4, kNeedsReset = 0x40;

    UINT32 ReadRegister(UINT64 offset, bool whole) final;
    void WriteRegister(UINT64 offset, UINT32 value) final;
    void WritePart(UINT64 offset, const BYTE* value, UINT64 length) final;
    void MemoryChanged(bool on) final;
    void Detached() final { Clear(); }
    void Reset() final;
    void Clear();
    void SetStatus(UINT32 status);
    void SetQueue(UINT64 offset, UINT32 value);

    const std::array<UINT32, 2> m_offers;  // features: those of the device, requests with a table of their own; virtio 1 (bit 32)
    std::vector<bool> m_direct;  // the queues whose event Hyper-V sets by itself; for its configuration thread only

    std::mutex m_work;  // everything below
    std::vector<Queue> m_queues;
    UINT32 m_status = 0;
    std::atomic<UINT32> m_interrupt = 0;   // read without it
    UINT32 m_offered = 0, m_accepted = 0;  // which half of the features the driver looks at
    std::array<UINT32, 2> m_features{};
    UINT16 m_selected = 0;
};

}  // namespace WM::Virtio
