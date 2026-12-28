// WSmacOS © 2026 Marek Wesołowski - wesmar
// Deflate in pieces, for data that need not be kept: the files of an installer package pass by until the wanted one comes.
#pragma once
#include <cstdint>
#include <functional>
#include <span>

namespace WM::Image {

// `take` gets what is unpacked, piece by piece, and says whether it wants more.
using TakeFn = std::function<bool(std::span<const std::uint8_t> data)>;
// `data`: without the header of zlib or gzip. False: it is damaged. True: it has come to its end, or `take` has enough.
bool Inflate(std::span<const std::uint8_t> data, const TakeFn& take);

}  // namespace WM::Image
