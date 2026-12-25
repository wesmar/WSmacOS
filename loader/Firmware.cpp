// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "Firmware.h"

// The compiler calls these on its own.
extern "C" void* memcpy(void* to, const void* from, size_t bytes);
extern "C" void* memset(void* to, int value, size_t bytes);
#pragma function(memcpy, memset)
extern "C" void* memcpy(void* to, const void* from, size_t bytes) {
    __movsb(static_cast<UINT8*>(to), static_cast<const UINT8*>(from), bytes);
    return to;
}
extern "C" void* memset(void* to, int value, size_t bytes) {
    __stosb(static_cast<UINT8*>(to), static_cast<UINT8>(value), bytes);
    return to;
}

namespace WM::Boot {
namespace {

EFI_SYSTEM_TABLE* g_system;

void SayToSerialPort(char c) {
    constexpr unsigned short kPort = 0x3F8, kState = kPort + 5;
    constexpr int kEmpty = 0x20, kMostTries = 1000;
    for (int i = 0; i < kMostTries && !(__inbyte(kState) & kEmpty); ++i) _mm_pause();
    __outbyte(kPort, static_cast<unsigned char>(c));
}

}  // namespace

void UseFirmware(EFI_SYSTEM_TABLE& system) { g_system = &system; }
EFI_SYSTEM_TABLE& System() { return *g_system; }
EFI_BOOT_SERVICES& Services() { return *g_system->BootServices; }

void Say(const char* text) {
    for (; *text; ++text) {
        SayToSerialPort(*text);
        wchar_t shown[]{static_cast<wchar_t>(*text), 0};
        if (g_system->ConOut) g_system->ConOut->OutputString(g_system->ConOut, reinterpret_cast<CHAR16*>(shown));
    }
}

void Note(const char* text, UINT64 number) {
    char digits[24];
    int count = 0;
    do digits[count++] = static_cast<char>('0' + number % 10); while (number /= 10);
    for (const char* c = "WSBoot: "; *c; ++c) SayToSerialPort(*c);
    for (; *text; ++text) SayToSerialPort(*text);
    while (count) SayToSerialPort(digits[--count]);
    SayToSerialPort('\r');
    SayToSerialPort('\n');
}

UINT64 Milliseconds() {
    constexpr unsigned long kReferenceTime = 0x40000020;  // of Hyper-V, in 100 ns
    constexpr UINT64 kTicks = 10'000;
    int id[4];
    __cpuid(id, 0x40000000);
    return id[1] == 0x7263694D ? __readmsr(kReferenceTime) / kTicks : 0;  // "Microsoft Hv"
}

void* Allocate(UINT64 bytes) {
    void* memory = nullptr;
    return EFI_ERROR(Services().AllocatePool(EfiLoaderData, bytes, &memory)) ? nullptr : memory;
}

File::~File() {
    if (m_file) m_file->Close(m_file);
    if (m_root) m_root->Close(m_root);
}

bool File::Open(EFI_HANDLE volume, const wchar_t* path) {
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL* system = nullptr;
    if (EFI_ERROR(Services().HandleProtocol(volume, &kFileSystem, reinterpret_cast<void**>(&system)))) return false;
    if (EFI_ERROR(system->OpenVolume(system, &m_root))) return false;
    return !EFI_ERROR(m_root->Open(m_root, &m_file, reinterpret_cast<CHAR16*>(const_cast<wchar_t*>(path)), EFI_FILE_MODE_READ, 0));
}

bool File::Read(UINT64 at, void* to, UINT64 bytes) {
    UINTN read = bytes;
    return !EFI_ERROR(m_file->SetPosition(m_file, at)) && !EFI_ERROR(m_file->Read(m_file, &read, to)) && read == bytes;
}

bool Disk::Open(const UINT8 (&number)[16]) {
    constexpr UINT64 kNumber = 56;  // in the header of the table, which is the second block
    UINTN count = 0;
    EFI_HANDLE* all = nullptr;
    if (EFI_ERROR(Services().LocateHandleBuffer(ByProtocol, &kBlockDevice, nullptr, &count, &all))) return false;
    for (UINTN i = 0; i < count; ++i) {
        EFI_BLOCK_IO_PROTOCOL* device = nullptr;
        if (EFI_ERROR(Services().HandleProtocol(all[i], &kBlockDevice, reinterpret_cast<void**>(&device)))) continue;
        if (device->Media->LogicalPartition || !device->Media->MediaPresent) continue;
        auto* const block = static_cast<UINT8*>(Allocate(device->Media->BlockSize));
        if (!block || EFI_ERROR(device->ReadBlocks(device, device->Media->MediaId, 1, device->Media->BlockSize, block))) continue;
        if (*reinterpret_cast<const UINT64*>(block) != 0x5452415020494645) continue;  // "EFI PART"
        bool same = true;
        for (UINT64 k = 0; k < sizeof(number); ++k) same &= block[kNumber + k] == number[k];
        if (!same) continue;
        m_device = device;
        return true;
    }
    return false;
}

bool Disk::Read(UINT64 at, void* to, UINT64 bytes) const {
    const UINT64 block = m_device->Media->BlockSize;
    return at % block == 0 && !EFI_ERROR(m_device->ReadBlocks(m_device, m_device->Media->MediaId, at / block, (bytes + block - 1) / block * block, to));
}

bool Disk::Write(UINT64 at, const void* from, UINT64 bytes) const {
    const UINT64 block = m_device->Media->BlockSize;
    return at % block == 0 && bytes % block == 0 && !EFI_ERROR(m_device->WriteBlocks(m_device, m_device->Media->MediaId, at / block, bytes, const_cast<void*>(from)));
}

UINT32 Crc32(const void* data, UINT64 bytes) {
    constexpr UINT32 kPolynomial = 0xEDB88320;
    const auto* at = static_cast<const UINT8*>(data);
    UINT32 sum = ~0u;
    for (; bytes; --bytes, ++at) {
        sum ^= *at;
        for (int bit = 0; bit < 8; ++bit) sum = sum >> 1 ^ (sum & 1 ? kPolynomial : 0);
    }
    return ~sum;
}

}  // namespace WM::Boot
