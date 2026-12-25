// WSmacOS © 2026 Marek Wesołowski - wesmar
// The file that WSmacOS.exe prepares for its boot loader, WSBoot.efi. All decisions are made here, on
// Windows; the loader reads the kernel to its place, fills in the addresses of this start and jumps.
// This header is shared with the loader: no standard library but the types.
#pragma once
#include <stdint.h>

extern "C" unsigned __int64 _mm_crc32_u64(unsigned __int64, unsigned __int64);
extern "C" unsigned int _mm_crc32_u8(unsigned int, unsigned char);

namespace WM::Boot {

inline uint32_t Checksum(const void* data, uint64_t bytes) {  // CRC-32C: 80 MB in about 10 ms
    const auto* at = static_cast<const uint8_t*>(data);
    uint64_t sum = 0xFFFFFFFF;
    for (; bytes >= 8; at += 8, bytes -= 8) sum = _mm_crc32_u64(sum, *reinterpret_cast<const uint64_t*>(at));
    auto rest = static_cast<uint32_t>(sum);
    for (; bytes; ++at, --bytes) rest = _mm_crc32_u8(rest, *at);
    return ~rest;
}

struct Part {  // of the file
    uint32_t offset, size;
};

struct StartFile {
    static constexpr uint64_t kMark = 0x31'30'74'6F'6F'42'53'57;  // "WSBoot01"
    static constexpr uint32_t kFirstAddress = 0x100000;           // of the image, when the kernel does not move
    static constexpr uint32_t kHeader = 0x100000;                 // of the collection, in the image
    static constexpr uint32_t kSmallest = 4096;                   // no part lies in the file before; all fits below 1 GB

    uint64_t mark;
    uint32_t checksum;    // CRC-32C of everything between this structure and the image
    uint32_t imageCheck;  // and of the image
    uint32_t entry;       // the first instruction of the kernel, in the image
    uint32_t usual;       // CRC-32C of the NVRAM value "efi-boot-device-data" with which this file may be used
    uint32_t once;        // not 0: something else than the usual start, wanted once; `usual` does not count
    uint32_t reserved;
    uint64_t diskBytes;   // of an image of a disk that macOS gets in memory, with its system on it; 0: there is none
    uint8_t diskPlace[16];  // the disk of the machine where it is, by the number in its partition table; all 0: it is
                            // the file "disk.dmg" beside this one
    Part diskPieces;      // DiskPiece: where on that disk
    Part addresses64;  // uint32_t each: where in the image an address of the kernel is; it moves with the kernel
    Part addresses32;
    Part arguments;    // KernelArguments
    Part tree;         // the device tree of the kernel
    Part values;       // Value: what the loader fills into the tree
    Part smbios;       // the tables; the loader writes their entry
    Part tables;       // more ACPI tables, one after the other
    Part renames;      // Rename: in the ACPI table of the firmware
    Part variables;    // Variable: of the firmware
    Part rootHash;     // of the sealed system volume, and Apple's signature of it
    Part manifest;
    Part image;        // last, on a page: the memory of the kernel from its first address on
};

struct DiskPiece { uint64_t at, bytes; };  // whole blocks, but for the last one

// What the loader tells WSmacOS.exe. It lies on the boot disk, in the room before its partition.
struct Report {
    static constexpr uint64_t kMark = 0x31'74'72'6F'70'65'52'57;  // "WReport1"
    static constexpr uint64_t kPlace = 512 * 1024;                // on the boot disk
    static constexpr uint8_t kBootDisk[16]{0xD5, 0x2C, 0x8E, 0x61, 0x4F, 0x9B, 0x43, 0x4A, 0xA7, 0x10, 'W', 'S', 'B', 'o', 'o', 't'};
    enum Wanted : uint32_t { kNothing, kUsual, kNext, kRecovery };

    uint64_t mark;
    Wanted wanted;       // what macOS wants to start, when it is not what the start file is for
    uint32_t usualBytes, nextBytes;
    char reason[236];    // why macOS was not started, when that is not the reason
    uint8_t usual[1920], next[1920];  // the NVRAM values "efi-boot-device-data" and "efi-boot-next-data"
};
static_assert(sizeof(Report) == 4096);

struct Value {
    enum Kind : uint32_t { kRandom, kRuntimeServices, kAcpi, kSmbios, kDisk };  // 64 random bytes, or an address of 8 bytes
    uint32_t offset;
    Kind kind;
};

struct Rename {  // the first `from` in the ACPI device `device` becomes `to`
    char device[4], from[4], to[4];
};

struct Variable {
    uint8_t group[16];  // a GUID
    char name[40];
    uint32_t size;
    uint32_t kept;  // 0: for this start only
    uint8_t value[20];
};

struct Screen {
    uint32_t display, rowBytes, width, height, depth;
    uint8_t rotate, reserved1[3];
    uint32_t reserved2[6];
    uint64_t address;
};

struct KernelArguments {  // boot_args of Apple's kernel (pexpert/i386/boot.h), version 2.1
    uint16_t revision, version;
    uint8_t efiMode, debugMode;
    uint16_t flags;
    char commandLine[1024];
    uint32_t memoryMap, memoryMapSize, descriptorSize, descriptorVersion;
    uint32_t oldScreen[6];
    uint32_t tree, treeSize;
    uint32_t kernel, kernelSize;  // the size counts everything the loader left behind the kernel, too
    uint32_t runtimePage, runtimePages;
    uint64_t runtimeAddressPage;
    uint32_t systemTable, slide;
    uint32_t performanceData[2], keyStore[2];
    uint64_t bootMemory[2], memorySize, busFrequency, pciSpace;
    uint32_t pciBuses[2], protection, protectionRights, smcLimit;
    uint16_t progress[2];
    Screen screen;
    uint32_t volumeKey[2];
    uint64_t header;  // of the collection
    uint64_t rootHash, rootHashSize, manifest, manifestSize;  // of the sealed system
    uint64_t recoverySeal[4];
    uint32_t reserved[692];
};
static_assert(sizeof(KernelArguments) == 4096);

}  // namespace WM::Boot
