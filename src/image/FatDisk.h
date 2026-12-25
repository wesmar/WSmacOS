// WSmacOS © 2026 Marek Wesołowski - wesmar
// Makes a disk with one FAT32 system partition out of a list of files, in one pass over a plain file.
// Windows does not mount anything for it, and a new version of the files is a new disk.
#pragma once
#include "support/Common.h"
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <variant>
#include <vector>

namespace WM::Image {

struct DiskFile {
    std::string path;  // on the disk: "EFI/BOOT/BOOTx64.efi", ASCII
    std::variant<std::filesystem::path, std::vector<std::uint8_t>> content;  // a file of Windows, or the bytes
};

// `label`: at most 11 characters. `number`: of the disk, for its partition table. The result is a fixed VHD that Hyper-V
// takes as it is; what lies there before 1 MiB, but for the table at its beginning, is zero and belongs to nobody.
Result<> WriteFatDisk(const std::filesystem::path& image, std::string_view label, std::span<const std::uint8_t, 16> number, std::span<const DiskFile> files);

}  // namespace WM::Image
