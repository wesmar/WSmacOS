// WSmacOS © 2026 Marek Wesołowski - wesmar
// Decoder for bzip2, with which older disk images of macOS are packed.
#pragma once
#include <cstdint>
#include <span>
#include <vector>

namespace WM::Image {

// Appends what the stream holds to `out`; at most `limit` bytes. False: it is damaged, or longer.
bool DecompressBzip2(std::span<const std::uint8_t> data, std::vector<std::uint8_t>& out, std::size_t limit);

}  // namespace WM::Image
