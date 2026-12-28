// WSmacOS © 2026 Marek Wesołowski - wesmar
// One text out of a property list of macOS, of both kinds: XML, and the binary one.
#pragma once
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace WM::Image {

// The text that stands under `key` at the top of the list, in UTF-8; empty: there is none.
std::string TextUnder(std::span<const std::uint8_t> list, std::string_view key);

}  // namespace WM::Image
