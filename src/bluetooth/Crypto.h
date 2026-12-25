// WSmacOS © 2026 Marek Wesołowski - wesmar
// Bluetooth security functions on Windows CNG (Core Vol 3 Part H 2.2): values are 128-bit and,
// as on the wire, least significant octet first.
#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <span>

namespace WM::Bt {

using Block = std::array<std::uint8_t, 16>;

// AES-128 with one key: Encrypt is the security function e of Bluetooth.
class Cipher {
public:
    explicit Cipher(const Block& key);
    ~Cipher();
    Cipher(const Cipher&) = delete;
    Cipher& operator=(const Cipher&) = delete;
    [[nodiscard]] Block Encrypt(const Block& plain) const;
    [[nodiscard]] Block Decrypt(const Block& secret) const;

private:
    void* m_key = nullptr;
};

// LE legacy pairing: what both sides prove that they know the same temporary key with. Each sends
// the confirm value of its random number first, and the number itself later.
class Confirmation {
public:
    // `request`, `response`: the 7 octets of these two messages; the addresses with their types (0 public, 1 random)
    Confirmation(std::span<const std::uint8_t, 7> request, std::span<const std::uint8_t, 7> response, std::uint8_t initiatorType, std::uint64_t initiator,
                 std::uint8_t responderType, std::uint64_t responder);
    [[nodiscard]] Block Confirm(const Block& key, const Block& random) const;  // the function c1
    // The random number that belongs to a confirm value: the way back, for whoever knows the key.
    [[nodiscard]] Block Random(const Block& key, const Block& confirm) const;
    // The number of six digits that the other side has made `confirm` with. Takes a second or two at most.
    [[nodiscard]] std::optional<std::uint32_t> Passkey(const Block& confirm, const Block& random) const;

private:
    Block m_first{}, m_second{};  // p1 and p2
};
Block KeyOf(std::uint32_t passkey);

// Cryptographically random bytes.
void RandomBytes(std::span<std::uint8_t> out);

}  // namespace WM::Bt
