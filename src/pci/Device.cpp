// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "pci/Device.h"
#include "support/Journal.h"
#include "support/Text.h"
#include <algorithm>
#include <cstring>
#include <format>

#pragma comment(lib, "vmdevicehost.lib")

namespace WM::Pci {
namespace {

constexpr UINT32 kCommand = 0x04, kCapabilities = 0x34, kMsix = 0x40, kMsixTable = 0x44, kMsixPending = 0x48;
constexpr UINT32 kMemoryDecoding = 0x0002, kCommandBits = 0x0406;  // memory, bus master, INTx disable
constexpr UINT32 kMsixEnable = 0x8000, kMsixMask = 0x4000;

}  // namespace

struct Device::Entry {
    static Device& Of(void* context) noexcept { return *static_cast<Device*>(context); }
    static HRESULT CALLBACK Initialize(PVOID) { return S_OK; }
    static void CALLBACK Teardown(PVOID) {}
    static HRESULT CALLBACK SetConfiguration(PVOID, UINT32, const LPCWSTR*) { return S_OK; }
    static HRESULT CALLBACK Details(PVOID context, PHDV_PCI_PNP_ID ids, UINT32 count, UINT32* bars) {
        const Identity& identity = Of(context).m_identity;
        *ids = identity.ids;
        for (UINT32 i = 0; i < count; ++i) bars[i] = i < identity.bars.size() ? identity.bars[i] : 0;
        return S_OK;
    }
    static HRESULT CALLBACK Start(PVOID context) { return Of(context).Start(); }
    static void CALLBACK Stop(PVOID) {}
    static HRESULT CALLBACK ReadConfig(PVOID context, UINT32 offset, UINT32* value) { return Of(context).ReadConfig(offset, *value); }
    static HRESULT CALLBACK WriteConfig(PVOID context, UINT32 offset, UINT32 value) { return Of(context).WriteConfig(offset, value); }
    static HRESULT CALLBACK Read(PVOID context, HDV_PCI_BAR_SELECTOR bar, UINT64 offset, UINT64 length, BYTE* value) {
        return Of(context).Read(bar, offset, length, value);
    }
    static HRESULT CALLBACK Write(PVOID context, HDV_PCI_BAR_SELECTOR bar, UINT64 offset, UINT64 length, const BYTE* value) {
        return Of(context).Write(bar, offset, length, value);
    }
    static constexpr HDV_PCI_DEVICE_INTERFACE kInterface{
        HdvPciDeviceInterfaceVersion1, Initialize, Teardown, SetConfiguration, Details, Start, Stop, ReadConfig, WriteConfig, Read, Write};
};

void Device::Detach() {
    {
        const std::scoped_lock guard(m_lock);
        m_attached = false;
    }
    Detached();
}

void Device::PowerOff() {
    {
        const std::scoped_lock guard(m_lock);
        m_handle = nullptr;
        m_command = m_control = 0;
        m_table = {};
        m_pending = 0;
    }
    Reset();
}

Result<> Device::Attach(HDV_HOST host, GuestMemory& memory) {
    m_memory = &memory;
    const HRESULT hr = HdvCreateDeviceInstance(host, HdvDeviceTypePCI, &m_identity.emulator, &m_identity.instance, &Entry::kInterface, this, &m_handle);
    if (FAILED(hr)) return Fail(ErrorText(Text::Get(IDS_ERR_DEVICE), static_cast<unsigned long>(hr)));
    const std::scoped_lock guard(m_lock);
    m_attached = true;
    return {};
}

bool Device::Took(HRESULT hr, std::wstring_view what) {
    if (FAILED(hr) && !m_told.exchange(true))
        Journal::Write(
            std::format(L"device {:04x}:{:04x}: without {}, 0x{:08X}", m_identity.ids.VendorID, m_identity.ids.DeviceID, what, static_cast<std::uint32_t>(hr)));
    return SUCCEEDED(hr);
}

HRESULT Device::Start() {
    m_memory->Open(m_handle);
    if (!m_memory->open() && m_memory->demanded()) {
        m_refusal = ErrorText(Text::Get(IDS_ERR_GUEST_MEMORY), static_cast<unsigned long>(m_memory->error()));
        return E_FAIL;
    }
    auto started = Started();
    m_refusal = started ? std::wstring() : std::move(started.error());
    return m_refusal.empty() ? S_OK : E_FAIL;
}

void Device::Interrupt(UINT32 vector) {
    const std::scoped_lock guard(m_lock);
    m_pending |= 1u << vector;
    Deliver();
}

void Device::Deliver() {
    if (!m_attached || !(m_control & kMsixEnable) || m_control & kMsixMask) return;
    for (UINT32 i = 0; i < m_identity.vectors; ++i) {
        const Vector& vector = m_table[i];
        if (!(m_pending >> i & 1) || vector.masked & 1) continue;
        m_pending &= ~(1u << i);
        const HRESULT hr = HdvDeliverGuestInterrupt(m_handle, vector.low | static_cast<UINT64>(vector.high) << 32, vector.data);
        ++(SUCCEEDED(hr) ? m_delivered : m_refused);
    }
}

HRESULT Device::ReadConfig(UINT32 offset, UINT32& value) {
    const std::scoped_lock guard(m_lock);
    switch (offset) {
    case kCommand: value = 0x0010'0000 | m_command; break;  // status: has a capabilities list
    case kCapabilities: value = kMsix; break;
    case kMsix: value = 0x11 | (m_identity.capabilities.empty() ? 0 : kMoreCapabilities << 8) | (m_control | (m_identity.vectors - 1)) << 16; break;
    case kMsixTable: value = static_cast<UINT32>(kTable); break;      // in BAR0
    case kMsixPending: value = static_cast<UINT32>(kPending); break;  // in BAR0
    default: {
        const UINT32 at = (offset - kMoreCapabilities) / 4;
        value = offset >= kMoreCapabilities && at < m_identity.capabilities.size() ? m_identity.capabilities[at] : 0;
    }
    }
    return S_OK;
}

HRESULT Device::WriteConfig(UINT32 offset, UINT32 value) {
    if (offset == kCommand) {
        bool changed = false;
        {
            const std::scoped_lock guard(m_lock);
            changed = ((m_command ^ value) & kMemoryDecoding) != 0;
            m_command = value & kCommandBits;
        }
        if (changed) MemoryChanged((value & kMemoryDecoding) != 0);
    } else if (offset == kMsix) {
        const std::scoped_lock guard(m_lock);
        m_control = (value >> 16) & (kMsixEnable | kMsixMask);
        if (m_pending) Deliver();
    }
    return S_OK;
}

HRESULT Device::Read(HDV_PCI_BAR_SELECTOR bar, UINT64 offset, UINT64 length, BYTE* value) {
    std::memset(value, 0, static_cast<std::size_t>(length));
    if (bar != HDV_PCI_BAR0) return S_OK;
    for (UINT64 done = 0; done < length && offset + done < kPage;) {
        const UINT64 at = offset + done, skip = at % 4, part = std::min<UINT64>(length - done, 4 - skip);
        UINT32 word = 0;
        if (at < kTable) {
            word = ReadRegister(at - skip, part == 4);
        } else {
            const std::scoped_lock guard(m_lock);
            if (at < kTable + sizeof m_table) std::memcpy(&word, reinterpret_cast<const BYTE*>(&m_table) + (at - skip - kTable), sizeof word);
            else if (at - skip == kPending) word = m_pending;
        }
        std::memcpy(value + done, reinterpret_cast<const BYTE*>(&word) + skip, static_cast<std::size_t>(part));
        done += part;
    }
    return S_OK;
}

HRESULT Device::Write(HDV_PCI_BAR_SELECTOR bar, UINT64 offset, UINT64 length, const BYTE* value) {
    if (!m_attached) return S_OK;
    if (bar == HDV_PCI_BAR0 && offset >= kTable) {
        const std::scoped_lock guard(m_lock);
        if (const UINT64 at = offset - kTable; at + length <= sizeof m_table) {
            std::memcpy(reinterpret_cast<BYTE*>(&m_table) + at, value, static_cast<std::size_t>(length));
            if (m_pending) Deliver();
        }
        return S_OK;
    }
    if (length != 4 || offset % 4) {  // registers and doorbells are 32 bits wide
        if (bar == HDV_PCI_BAR0) WritePart(offset, value, length);
        return S_OK;
    }
    UINT32 word = 0;
    std::memcpy(&word, value, sizeof word);
    if (bar == HDV_PCI_BAR0) WriteRegister(offset, word);
    else WriteBar(bar, offset, word);
    return S_OK;
}

}  // namespace WM::Pci
