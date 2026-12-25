// WSmacOS © 2026 Marek Wesołowski - wesmar
// How much the machines of Hyper-V have read from a disk file: a macOS that still starts, on however slow a computer,
// goes on reading, one that hangs does not.
#pragma once
#include <cstdint>
#include <optional>
#include <string>

namespace WM::Vmm {

// None: Windows does not count, or no machine uses the file.
[[nodiscard]] std::optional<std::uint64_t> ReadsFrom(std::wstring disk);

}  // namespace WM::Vmm
