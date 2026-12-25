// WSmacOS © 2026 Marek Wesołowski - wesmar
// What this virtual Mac is, and the SMBIOS tables in which Apple's drivers read it.
#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace WM::Boot {

inline constexpr std::string_view kModel = "iMac20,1", kBoard = "Mac-CFF7D910A743CAAF";
inline constexpr std::uint64_t kFeatures = 0x8'FFB3F066, kKnownFeatures = 0x8'FFFFFFFF;  // of the firmware of this model

struct Mac {
    std::string serial, boardSerial;
    std::array<std::uint8_t, 16> identity{};  // its UUID; the first three numbers of it low byte first
    std::array<std::uint8_t, 6> network{};    // the address of its network adapter
};

// All tables, one after the other, without their entry.
std::vector<std::uint8_t> DescribeMac(const Mac& mac, std::uint64_t memory, std::uint32_t processors);

}  // namespace WM::Boot
