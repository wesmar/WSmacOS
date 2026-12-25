// WSmacOS © 2026 Marek Wesołowski - wesmar
// Decoder for .xz data (LZMA2), the compression inside Apple's installer packages.
#pragma once
#include "support/Common.h"
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace WM::Image {

// Appends the contents of one .xz stream to `out`; at most `limit` bytes.
Result<> DecompressXz(std::span<const std::uint8_t> data, std::vector<std::uint8_t>& out, std::size_t limit);

}  // namespace WM::Image
