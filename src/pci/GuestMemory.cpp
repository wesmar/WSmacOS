// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "pci/GuestMemory.h"
#include <algorithm>
#include <utility>

namespace WM::Pci {
namespace {

constexpr UINT64 kMegabyte = 1ull << 20, k4Gigabytes = 1ull << 32;
constexpr UINT64 kMostAtOnce = 1ull << 31;  // Hyper-V takes the size as 32 bits

std::atomic<GuestMemory*> g_memory = nullptr;  // for the exception handler

}  // namespace

GuestMemory::GuestMemory(std::uint64_t megabytes) {
    const UINT64 size = megabytes * kMegabyte, low = std::min(size, k4Gigabytes - kGapMb * kMegabyte);
    m_ranges.push_back({.address = 0, .size = low, .at = nullptr});
    for (UINT64 done = low; done < size;) {
        const UINT64 part = std::min(size - done, kMostAtOnce);
        m_ranges.push_back({.address = k4Gigabytes + done - low, .size = part, .at = nullptr});
        done += part;
    }
    g_memory = this;
    m_handler = AddVectoredExceptionHandler(1, Fault);
}

GuestMemory::~GuestMemory() {
    Close();
    if (m_handler) RemoveVectoredExceptionHandler(m_handler);
    g_memory = nullptr;
}

void GuestMemory::Open(HDV_DEVICE device) {
    const std::scoped_lock guard(m_lock);
    if (m_device) return;
    m_device = device;
    m_error = S_OK;
    for (Range& range : m_ranges) {
        void* at = nullptr;
        m_error = HdvCreateGuestMemoryAperture(device, range.address, static_cast<UINT32>(range.size), FALSE, &at);
        if (FAILED(m_error)) break;
        range.at = static_cast<BYTE*>(at);
    }
    m_open = SUCCEEDED(m_error);
}

void GuestMemory::Close() {
    const std::scoped_lock guard(m_lock);
    m_open = false;
    for (Range& range : m_ranges) {
        BYTE* const at = std::exchange(range.at, nullptr);
        if (BYTE* const ours = std::exchange(range.ours, nullptr)) VirtualFree(ours, 0, MEM_RELEASE);
        else if (at) HdvDestroyGuestMemoryAperture(m_device, at);  // fails when the memory is gone already
    }
    m_device = nullptr;
}

BYTE* GuestMemory::At(UINT64 address, UINT64 size) const noexcept {
    if (m_open)
        for (const Range& range : m_ranges)
            if (address >= range.address && address - range.address < range.size)
                return size <= range.size - (address - range.address) ? range.at + (address - range.address) : nullptr;
    return nullptr;
}

LONG CALLBACK GuestMemory::Fault(EXCEPTION_POINTERS* fault) {
    const EXCEPTION_RECORD& record = *fault->ExceptionRecord;
    if (record.ExceptionCode != EXCEPTION_ACCESS_VIOLATION) return EXCEPTION_CONTINUE_SEARCH;
    GuestMemory* const memory = g_memory;
    return memory && record.NumberParameters >= 2 && memory->Replace(reinterpret_cast<const BYTE*>(record.ExceptionInformation[1]))
               ? EXCEPTION_CONTINUE_EXECUTION : EXCEPTION_CONTINUE_SEARCH;
}

// Several threads can get here at once; no lock, the thread that failed may hold any. Hyper-V takes the
// pages first and gives the addresses back a moment later: a page of ours can go once with them.
bool GuestMemory::Replace(const BYTE* address) noexcept {
    thread_local const BYTE* last = nullptr;
    thread_local int times = 0;
    times = address == last ? times + 1 : 0;
    last = address;
    if (times > 64) return false;  // it does not help
    for (Range& range : m_ranges) {
        if (!range.at || address < range.at || address >= range.at + range.size) continue;
        MEMORY_BASIC_INFORMATION now{};
        if (!VirtualQuery(address, &now, sizeof now)) return false;
        // All of the range at once, so that nothing else can come to lie at these addresses.
        if (now.State == MEM_FREE)
            if (void* ours = VirtualAlloc(range.at, static_cast<SIZE_T>(range.size), MEM_RESERVE, PAGE_READWRITE)) range.ours = static_cast<BYTE*>(ours);
        // When it fails, another thread or Hyper-V was at it: the access is tried again.
        if (now.State != MEM_COMMIT) VirtualAlloc(const_cast<BYTE*>(address), 1, MEM_COMMIT, PAGE_READWRITE);
        return true;
    }
    return false;
}

}  // namespace WM::Pci
