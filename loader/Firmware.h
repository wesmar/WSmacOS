// WSmacOS © 2026 Marek Wesołowski - wesmar
// The little of the UEFI firmware that WSBoot uses. No library of EDK II, no C runtime.
#pragma once
#include <intrin.h>
#pragma warning(push)
#pragma warning(disable : 4201 4324)
#include <Uefi.h>
#include <Protocol/BlockIo.h>
#include <Protocol/GraphicsOutput.h>
#include <Protocol/LoadedImage.h>
#include <Protocol/SimpleFileSystem.h>
#pragma warning(pop)

namespace WM::Boot {

inline constexpr UINT64 kPage = 4096;
constexpr UINT64 PageUp(UINT64 bytes) { return (bytes + kPage - 1) & ~(kPage - 1); }
constexpr UINT64 Smaller(UINT64 a, UINT64 b) { return a < b ? a : b; }

// The firmware takes the names of its interfaces as variables.
inline EFI_GUID kLoadedImage = EFI_LOADED_IMAGE_PROTOCOL_GUID;
inline EFI_GUID kFileSystem = EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID;
inline EFI_GUID kBlockDevice = EFI_BLOCK_IO_PROTOCOL_GUID;
inline EFI_GUID kGraphics = EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID;
inline constexpr EFI_GUID kAcpi2{0x8868E871, 0xE4F1, 0x11D3, {0xBC, 0x22, 0x00, 0x80, 0xC7, 0x3C, 0x88, 0x81}};
inline constexpr EFI_GUID kAcpi1{0xEB9D2D30, 0x2D88, 0x11D3, {0x9A, 0x16, 0x00, 0x90, 0x27, 0x3F, 0xC1, 0x4D}};
inline constexpr EFI_GUID kSmbiosTable{0xEB9D2D31, 0x2D88, 0x11D3, {0x9A, 0x16, 0x00, 0x90, 0x27, 0x3F, 0xC1, 0x4D}};

void UseFirmware(EFI_SYSTEM_TABLE& system);
[[nodiscard]] EFI_SYSTEM_TABLE& System();
[[nodiscard]] EFI_BOOT_SERVICES& Services();

void Say(const char* text);  // to the serial port and to the screen
void Note(const char* text, UINT64 number);  // to the serial port only: "text number"
[[nodiscard]] UINT64 Milliseconds();         // since the virtual machine started
[[nodiscard]] void* Allocate(UINT64 bytes);  // null: no memory. Never freed: the kernel gets it all.

class File {
public:
    File() = default;
    ~File();
    File(const File&) = delete;
    File& operator=(const File&) = delete;
    [[nodiscard]] bool Open(EFI_HANDLE volume, const wchar_t* path);
    [[nodiscard]] bool Read(UINT64 at, void* to, UINT64 bytes);

private:
    EFI_FILE_PROTOCOL *m_root = nullptr, *m_file = nullptr;
};

// A whole disk, with its partition table.
class Disk {
public:
    [[nodiscard]] bool Open(const UINT8 (&number)[16]);  // the one in the table
    // `at` and all bytes but those of the last block are whole blocks; `to` has room for that one.
    [[nodiscard]] bool Read(UINT64 at, void* to, UINT64 bytes) const;
    [[nodiscard]] bool Write(UINT64 at, const void* from, UINT64 bytes) const;

private:
    EFI_BLOCK_IO_PROTOCOL* m_device = nullptr;
};

[[nodiscard]] UINT32 Crc32(const void* data, UINT64 bytes);  // the one of UEFI's tables

}  // namespace WM::Boot
