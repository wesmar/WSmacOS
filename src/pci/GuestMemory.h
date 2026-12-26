// WSmacOS © 2026 Marek Wesołowski - wesmar
// The RAM of the machine, mapped into this process: our devices read and write it as a PCI card would.
// Without it every access is a call into Hyper-V, 60 us each.
//
// Hyper-V takes the memory back when the machine ends, at a moment of its own choosing. What still
// copies then gets empty pages at the same addresses instead, until Close.
#pragma once
#include "support/Common.h"
#include <Windows.h>
#include <hypervdevicevirtualization.h>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <vector>

namespace WM::Pci {

class GuestMemory {
public:
    struct Range {
        UINT64 address, size;  // of the machine
        BYTE* at;              // here
        BYTE* ours = nullptr;  // our own pages there, once Hyper-V has taken its away
    };
    static constexpr std::uint32_t kGapMb = 2304;  // below 4 GiB, where the machine has no RAM but its devices

    explicit GuestMemory(std::uint64_t megabytes);  // one at a time in a process
    ~GuestMemory();
    GuestMemory(const GuestMemory&) = delete;
    GuestMemory& operator=(const GuestMemory&) = delete;

    // Possible from the start callback of a device on. The first device that asks opens it for all.
    void Open(HDV_DEVICE device);
    // Whether a device refuses to start without it, so that the machine can be tried in another way.
    void Demand(bool demanded) noexcept { m_demanded = demanded; }
    [[nodiscard]] bool demanded() const noexcept { return m_demanded; }
    // Before the device host is torn down, with every device detached.
    void Close();

    [[nodiscard]] bool open() const noexcept { return m_open; }
    [[nodiscard]] HRESULT error() const noexcept { return m_error; }
    [[nodiscard]] const std::vector<Range>& ranges() const noexcept { return m_ranges; }
    // nullptr when it is not open, or not all of that is RAM.
    [[nodiscard]] BYTE* At(UINT64 address, UINT64 size) const noexcept;

private:
    static LONG CALLBACK Fault(EXCEPTION_POINTERS* fault);
    bool Replace(const BYTE* address) noexcept;

    std::vector<Range> m_ranges;  // the addresses here are set while it is open
    std::mutex m_lock;            // Open and Close
    std::atomic<bool> m_open = false, m_demanded = false;
    HDV_DEVICE m_device = nullptr;
    HRESULT m_error = S_OK;
    void* m_handler = nullptr;
};

}  // namespace WM::Pci
