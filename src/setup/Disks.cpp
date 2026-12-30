// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "setup/Disks.h"
#include "image/VirtualDisk.h"
#include "support/Handle.h"
#include <initguid.h>
#include <virtdisk.h>
#include <array>
#include <cstring>

#pragma comment(lib, "virtdisk.lib")

namespace WM::Setup {
namespace {

// Hyper-V gives back whole blocks only. With small ones the file is 3 GB smaller than with its usual 32 MB, and macOS is
// as fast.
constexpr ULONG kBlock = 1u << 20, kSector = 512, kPhysicalSector = 4096;

DWORD Open(const std::filesystem::path& disk, VIRTUAL_DISK_ACCESS_MASK access, KernelHandle& opened) {
    VIRTUAL_STORAGE_TYPE type{VIRTUAL_STORAGE_TYPE_DEVICE_VHDX, VIRTUAL_STORAGE_TYPE_VENDOR_MICROSOFT};
    return OpenVirtualDisk(&type, disk.c_str(), access, OPEN_VIRTUAL_DISK_FLAG_NONE, nullptr, opened.put());
}

}  // namespace

Result<> MakeSystemDisk(const std::filesystem::path& disk, std::uint64_t bytes) {
    VIRTUAL_STORAGE_TYPE type{VIRTUAL_STORAGE_TYPE_DEVICE_VHDX, VIRTUAL_STORAGE_TYPE_VENDOR_MICROSOFT};
    CREATE_VIRTUAL_DISK_PARAMETERS parameters{};
    parameters.Version = CREATE_VIRTUAL_DISK_VERSION_2;
    parameters.Version2.MaximumSize = bytes;
    parameters.Version2.BlockSizeInBytes = kBlock;
    parameters.Version2.SectorSizeInBytes = kSector;
    parameters.Version2.PhysicalSectorSizeInBytes = kPhysicalSector;
    KernelHandle made;
    const DWORD error = CreateVirtualDisk(
        &type, disk.c_str(), VIRTUAL_DISK_ACCESS_NONE, nullptr, CREATE_VIRTUAL_DISK_FLAG_NONE, 0, &parameters, nullptr, made.put());
    return error ? Fail(ErrorText(disk.wstring(), error)) : Result<>{};
}

Result<std::uint64_t> ShrinkSystemDisk(const std::filesystem::path& disk) {
    const auto size = [&] {
        std::error_code error;
        const std::uintmax_t bytes = std::filesystem::file_size(disk, error);
        return error ? 0 : static_cast<std::uint64_t>(bytes);
    };
    const std::uint64_t before = size();
    KernelHandle opened;
    DWORD error = Open(disk, VIRTUAL_DISK_ACCESS_METAOPS, opened);
    COMPACT_VIRTUAL_DISK_PARAMETERS parameters{};
    parameters.Version = COMPACT_VIRTUAL_DISK_VERSION_1;
    if (!error) error = CompactVirtualDisk(opened.get(), COMPACT_VIRTUAL_DISK_FLAG_NO_ZERO_SCAN, &parameters, nullptr);
    if (error) return Fail(ErrorText(disk.wstring(), error));
    opened.reset();
    const std::uint64_t after = size();
    return before > after ? before - after : 0;
}

std::uint64_t MostOf(const std::filesystem::path& disk) {
    KernelHandle opened;
    GET_VIRTUAL_DISK_INFO info{};
    info.Version = GET_VIRTUAL_DISK_INFO_SIZE;
    ULONG size = sizeof info;
    return Open(disk, VIRTUAL_DISK_ACCESS_GET_INFO, opened) || GetVirtualDiskInformation(opened.get(), &size, &info, nullptr) ? 0 : info.Size.VirtualSize;
}

Result<> GrowSystemDisk(const std::filesystem::path& disk, std::uint64_t bytes) {
    KernelHandle opened;
    DWORD error = Open(disk, VIRTUAL_DISK_ACCESS_METAOPS | VIRTUAL_DISK_ACCESS_GET_INFO, opened);
    RESIZE_VIRTUAL_DISK_PARAMETERS parameters{};
    parameters.Version = RESIZE_VIRTUAL_DISK_VERSION_1;
    parameters.Version1.NewSize = bytes;
    if (!error) error = ResizeVirtualDisk(opened.get(), RESIZE_VIRTUAL_DISK_FLAG_NONE, &parameters, nullptr);
    return error ? Fail(ErrorText(disk.wstring(), error)) : Result<>{};
}

// The partition table names the last sector of the disk, where its copy is.
bool Grown(const std::filesystem::path& disk) {
    const auto opened = Image::VirtualDisk::Open(disk);
    std::array<std::uint8_t, kSector> head;
    std::uint64_t last = 0;
    if (!opened || !(*opened)->Read(kSector, head) || std::memcmp(head.data(), "EFI PART", 8) != 0) return false;
    std::memcpy(&last, head.data() + 32, sizeof last);
    return (last + 1) * kSector < (*opened)->size();
}

}  // namespace WM::Setup
