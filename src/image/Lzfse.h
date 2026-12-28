// WSmacOS © 2026 Marek Wesołowski - wesmar
// Decoder for LZFSE, Apple's own compression, with its small sister LZVN: newer disk images are packed with it.
#pragma once
#include <cstdint>
#include <span>
#include <vector>

namespace WM::Image {

// Appends what the stream holds to `out`; at most `limit` bytes. False: it is damaged, or longer.
bool DecompressLzfse(std::span<const std::uint8_t> data, std::vector<std::uint8_t>& out, std::size_t limit);

}  // namespace WM::Image
