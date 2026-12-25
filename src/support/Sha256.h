// WSmacOS © 2026 Marek Wesołowski - wesmar
// SHA-256 of data that comes in pieces (Windows CNG).
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace WM {

class Sha256 {
public:
    using Digest = std::array<std::uint8_t, 32>;  // all zeros: Windows could not hash

    Sha256();
    ~Sha256();
    Sha256(const Sha256&) = delete;
    Sha256& operator=(const Sha256&) = delete;

    void Update(std::span<const std::uint8_t> data);
    Digest Finish();  // the hash is ready for new data afterwards

private:
    void* m_hash = nullptr;
};

}  // namespace WM
