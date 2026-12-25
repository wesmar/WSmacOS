// WSmacOS © 2026 Marek Wesołowski - wesmar
// Taking macOS away again.
#pragma once
#include "support/Common.h"
#include <cstdint>
#include <filesystem>
#include <vector>

namespace WM::Setup {

// What this program has put into the folder of a machine, macOS or a part of its installation: its bytes on the
// drive; 0: there is nothing.
[[nodiscard]] std::uint64_t Removable(const std::filesystem::path& folder);

// These files and folders, whether they are there or not; the disk of macOS comes first.
[[nodiscard]] std::vector<std::filesystem::path> FilesOf(const std::filesystem::path& folder);

// Deletes that, and nothing else there. Not while a machine runs.
Result<> Remove(const std::filesystem::path& folder);
// The same, for who holds the machine already.
Result<> Delete(const std::filesystem::path& folder);
// Only when nothing of anybody else is in it, and when it is no link: a drive may be mounted there.
void DeleteEmpty(const std::filesystem::path& folder);

// What the user of Windows has of this program besides: shortcuts to apps of macOS, settings, logs.
void ForgetUser();

}  // namespace WM::Setup
