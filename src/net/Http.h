// WSmacOS © 2026 Marek Wesołowski - wesmar
// HTTP over WinHTTP: small answers in memory and large files that go on where they stopped.
// HTTPS only, unless the caller checks by itself who made the data.
#pragma once
#include "support/Common.h"
#include <array>
#include <cstdint>
#include <filesystem>
#include <stop_token>
#include <string>
#include <vector>

namespace WM::Net {

struct Request {
    std::wstring url;
    std::wstring headers;  // "Name: value\r\n" each
    std::string body;      // sent with POST; empty: GET
    bool open = false;     // plain HTTP will do: the data carries a signature that is checked
};

struct Answer {
    std::string body;
    std::wstring cookie;  // the first cookie the server set, without its attributes
};

// At most `limit` bytes, as they came.
Result<Answer> Fetch(const Request& request, std::size_t limit, std::stop_token stop);

// A file in parts whose checksums are known beforehand.
struct Chunk {
    std::uint32_t bytes = 0;
    std::array<std::uint8_t, 32> sha256{};
};

// Loads `request` into `part`. What is there already is checked and kept up to the first wrong
// chunk. A chunk that arrives damaged is loaded again; `attempts` counts failures in a row.
Result<> Download(
    const Request& request, const std::filesystem::path& part, const std::vector<Chunk>& chunks, int attempts, const ProgressFn& progress, const LogFn& log,
    std::stop_token stop);

}  // namespace WM::Net
