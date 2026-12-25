// WSmacOS © 2026 Marek Wesołowski - wesmar
// The disk for macOS.
#pragma once
#include "support/Common.h"
#include <cstdint>
#include <filesystem>

namespace WM::Setup {

// Grows on the drive with what macOS writes, up to this size.
Result<> MakeSystemDisk(const std::filesystem::path& disk, std::uint64_t bytes);
// Gives Windows back what macOS no longer uses: macOS names the free blocks (TRIM), but Hyper-V keeps them in the
// file until it is asked. For a disk that no machine uses. The bytes by which the file is smaller now.
Result<std::uint64_t> ShrinkSystemDisk(const std::filesystem::path& disk);

// The most that this disk can hold; 0: a machine uses it, or it cannot be read.
[[nodiscard]] std::uint64_t MostOf(const std::filesystem::path& disk);
// Up to `bytes` from now on. Its file does not grow by that, and macOS sees it when kStretch has run there.
Result<> GrowSystemDisk(const std::filesystem::path& disk, std::uint64_t bytes);
// Whether the disk has grown, and macOS does not use the new part yet.
[[nodiscard]] bool Grown(const std::filesystem::path& disk);
// For a shell of root in macOS: its container takes the whole disk. macOS checks the container first, for half a minute,
// and everything goes on meanwhile.
inline constexpr char kStretch[] = R"(part=$(/usr/sbin/diskutil list physical | /usr/bin/awk '/Apple_APFS/ { print $NF; exit }')
/usr/bin/yes | /usr/sbin/diskutil repairDisk "${part%s*}" > /dev/null 2>&1
said=$(/usr/sbin/diskutil apfs resizeContainer "$part" 0 2>&1) || echo "$said" | /usr/bin/tail -n 1
)";

}  // namespace WM::Setup
