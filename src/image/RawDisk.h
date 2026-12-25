// WSmacOS © 2026 Marek Wesołowski - wesmar
// A plain file as a disk of the virtual machine: a fixed VHD is the data itself with a 512-byte
// footer behind it, so nothing has to be copied. The guest reads the bytes from its raw disk device.
#pragma once
#include "support/Common.h"
#include <cstdint>
#include <filesystem>
#include <span>

namespace WM::Image {

// Pads the file to a whole MiB and appends the footer; a file that has one already is left alone.
Result<> MakeRawDisk(const std::filesystem::path& file);
Result<> WriteRawDisk(const std::filesystem::path& file, std::span<const std::uint8_t> data);

}  // namespace WM::Image
