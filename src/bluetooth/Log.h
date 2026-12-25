// WSmacOS © 2026 Marek Wesołowski - wesmar
// The lines of the Bluetooth bridge in the log of the run (support/Journal.h). People send that log to
// strangers: of an address only its end is written, and names of devices do not belong into a line.
#pragma once
#include <chrono>
#include <format>
#include <string>
#include <string_view>

namespace WM::Bt {

void LogLine(std::string_view text);

template <class... Args>
void Log(std::format_string<Args...> format, Args&&... args) {
    LogLine(std::format(format, std::forward<Args>(args)...));
}

// ", Windows took N ms" when a call begun at `since` took a second or longer, otherwise nothing.
std::string Slow(std::chrono::steady_clock::time_point since);

// "Hex dump" of a packet, at most `limit` bytes.
std::string Hex(const void* data, std::size_t size, std::size_t limit = 48);

}  // namespace WM::Bt
