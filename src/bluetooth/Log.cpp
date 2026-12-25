// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "bluetooth/Log.h"
#include "support/Journal.h"
#include "support/Common.h"
#include <algorithm>
#include <cctype>

namespace WM::Bt {

namespace {

constexpr std::size_t kAddress = 12, kShown = 4;  // digits

bool Digit(char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; }

}  // namespace

void LogLine(std::string_view text) {
    std::string line = "bluetooth: ";
    while (!text.empty()) {
        std::size_t digits = static_cast<std::size_t>(std::ranges::find_if_not(text, Digit) - text.begin());
        const bool address = digits == kAddress;
        if (address) line += "..";
        const std::size_t taken = std::max<std::size_t>(digits, 1);
        line += text.substr(address ? kAddress - kShown : 0, address ? kShown : taken);
        text.remove_prefix(taken);
    }
    Journal::Write(FromUtf8(line));
}

std::string Slow(std::chrono::steady_clock::time_point since) {
    const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - since);
    return took >= std::chrono::seconds(1) ? std::format(", Windows took {} ms", took.count()) : std::string();
}

std::string Hex(const void* data, std::size_t size, std::size_t limit) {
    const auto* bytes = static_cast<const unsigned char*>(data);
    std::string out;
    for (std::size_t i = 0; i < size && i < limit; ++i) out += std::format("{:02x}", bytes[i]);
    if (size > limit) out += std::format("... ({} bytes)", size);
    return out;
}

}  // namespace WM::Bt
