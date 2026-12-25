// WSmacOS © 2026 Marek Wesołowski - wesmar
// A PCI device of ours inside the virtual machine (Host Device Virtualization, vmdevicehost.dll).
//
// Common to all of them: BAR0 is a 4 KiB page of 32-bit registers, with the MSI-X table at 0x800 and
// its pending bits at 0xC00. The table is ours: the guest fills it, and every interrupt takes its
// address and data from there. An interrupt raised while its vector is masked is delivered when the
// guest unmasks it.
#pragma once
#include "pci/GuestMemory.h"
#include <Windows.h>
#include <hypervdevicevirtualization.h>
#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <span>

namespace WM::Pci {

inline constexpr UINT32 kMoreCapabilities = 0x4C;  // in the configuration space, behind MSI-X
inline constexpr UINT32 kMostVectors = 4;

struct Identity {
    GUID emulator;  // the kind of device
    GUID instance;  // this one: Data2 and Data3 have to differ between the devices of a machine, Hyper-V
                    // makes the logical device number from them and refuses a second one (0xC0350005)
    HDV_PCI_PNP_ID ids;
    std::array<UINT32, HDV_PCI_BAR_COUNT> bars;  // what the BARs read back after writing all ones
    std::span<const UINT32> capabilities{};      // more PCI capabilities, a list that begins at kMoreCapabilities
    UINT32 vectors = 1;                          // of MSI-X, up to kMostVectors
};

// One half of a register of 64 bits, as the guest writes it.
inline void SetHalf(UINT64& value, bool high, UINT32 half) {
    value = high ? (value & 0xFFFF'FFFF) | static_cast<UINT64>(half) << 32 : (value & ~0xFFFF'FFFFull) | half;
}

class Device {
public:
    explicit Device(const Identity& identity) : m_identity(identity) {}
    virtual ~Device() = default;
    Device(const Device&) = delete;
    Device& operator=(const Device&) = delete;

    // Offers the device to the machine the host belongs to; before the machine starts. The memory
    // outlives the attachment.
    Result<> Attach(HDV_HOST host, GuestMemory& memory);
    // Before the machine is ended: afterwards the device raises no interrupt, takes no write of the
    // guest and does not touch its memory.
    void Detach();
    // After that: back to the state after power-on, for the next Attach.
    void PowerOff();
    void Interrupt(UINT32 vector = 0);

    // Why the device kept its machine from starting; empty when it did not.
    [[nodiscard]] const std::wstring& refusal() const noexcept { return m_refusal; }
    [[nodiscard]] const Identity& identity() const noexcept { return m_identity; }
    [[nodiscard]] std::uint64_t delivered() const noexcept { return m_delivered; }
    [[nodiscard]] std::uint64_t refused() const noexcept { return m_refused; }

protected:
    static constexpr UINT64 kTable = 0x800, kPending = 0xC00, kPage = 4096;

    // BAR0 below the table. `whole` is false for a read narrower than the register.
    virtual UINT32 ReadRegister(UINT64 offset, bool whole) = 0;
    virtual void WriteRegister(UINT64 offset, UINT32 value) = 0;
    // A write there that is not one whole register.
    virtual void WritePart(UINT64, const BYTE*, UINT64) {}
    // The other BARs, where the device has no memory of its own mapped.
    virtual void WriteBar(HDV_PCI_BAR_SELECTOR, UINT64, UINT32) {}
    // The guest switched the memory decoding of the device. Ranges are mapped when it goes on, because
    // the BARs have no addresses before that, and have to be gone before it goes off.
    virtual void MemoryChanged(bool) {}
    // The machine is about to run, its memory is mapped if it can be. An error keeps it from starting.
    virtual Result<> Started() { return {}; }
    // Let go of the memory of the guest.
    virtual void Detached() {}
    virtual void Reset() {}

    // Windows refuses something that makes the device faster, and we do without it: the log has to say so.
    // Gives back whether Windows took it.
    bool Took(HRESULT hr, std::wstring_view what);

    [[nodiscard]] HDV_DEVICE handle() const noexcept { return m_handle; }
    [[nodiscard]] const GuestMemory& guest() const noexcept { return *m_memory; }

private:
    struct Entry;  // the callbacks HDV calls
    struct Vector {
        UINT32 low = 0, high = 0, data = 0, masked = 1;  // address and data
    };
    using Table = std::array<Vector, kMostVectors>;
    void Deliver();  // under m_lock
    HRESULT Start();
    HRESULT ReadConfig(UINT32 offset, UINT32& value);
    HRESULT WriteConfig(UINT32 offset, UINT32 value);
    HRESULT Read(HDV_PCI_BAR_SELECTOR bar, UINT64 offset, UINT64 length, BYTE* value);
    HRESULT Write(HDV_PCI_BAR_SELECTOR bar, UINT64 offset, UINT64 length, const BYTE* value);

    const Identity m_identity;
    std::atomic<bool> m_told = false;  // once for each device is enough
    HDV_DEVICE m_handle = nullptr;  // belongs to the HDV host
    GuestMemory* m_memory = nullptr;
    std::wstring m_refusal;
    std::atomic<bool> m_attached = false;  // changed with the lock
    std::mutex m_lock;              // everything below
    UINT32 m_command = 0;
    UINT32 m_control = 0;                     // MSI-X message control: enable, function mask
    Table m_table;
    UINT32 m_pending = 0;                     // a bit for each vector
    std::atomic<std::uint64_t> m_delivered = 0, m_refused = 0;
};

}  // namespace WM::Pci
