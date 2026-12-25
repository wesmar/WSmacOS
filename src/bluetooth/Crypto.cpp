// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "bluetooth/Crypto.h"
#include <Windows.h>
#include <bcrypt.h>
#include <algorithm>
#include <stdexcept>

#pragma comment(lib, "bcrypt.lib")

namespace WM::Bt {
namespace {

// AES works on the most significant octet first; Bluetooth sends the least significant first.
Block Reversed(const Block& block) {
    Block other;
    std::reverse_copy(block.begin(), block.end(), other.begin());
    return other;
}

Block Differing(Block one, const Block& other) {
    for (std::size_t i = 0; i < one.size(); ++i) one[i] ^= other[i];
    return one;
}

}  // namespace

Cipher::Cipher(const Block& key) {
    Block bytes = Reversed(key);
    if (!BCRYPT_SUCCESS(BCryptGenerateSymmetricKey(BCRYPT_AES_ECB_ALG_HANDLE, &m_key, nullptr, 0, bytes.data(), static_cast<ULONG>(bytes.size()), 0)))
        throw std::runtime_error("AES-128 unavailable");
}

Cipher::~Cipher() { BCryptDestroyKey(m_key); }

Block Cipher::Encrypt(const Block& plain) const {
    Block bytes = Reversed(plain);
    ULONG written = 0;
    if (!BCRYPT_SUCCESS(BCryptEncrypt(m_key, bytes.data(), 16, nullptr, nullptr, 0, bytes.data(), 16, &written, 0))) throw std::runtime_error("AES-128 failed");
    return Reversed(bytes);
}

Block Cipher::Decrypt(const Block& secret) const {
    Block bytes = Reversed(secret);
    ULONG written = 0;
    if (!BCRYPT_SUCCESS(BCryptDecrypt(m_key, bytes.data(), 16, nullptr, nullptr, 0, bytes.data(), 16, &written, 0))) throw std::runtime_error("AES-128 failed");
    return Reversed(bytes);
}

Confirmation::Confirmation(std::span<const std::uint8_t, 7> request, std::span<const std::uint8_t, 7> response, std::uint8_t initiatorType, std::uint64_t initiator,
                           std::uint8_t responderType, std::uint64_t responder) {
    // p1 = response || request || responder's type || initiator's, p2 = padding || initiator || responder.
    m_first[0] = initiatorType;
    m_first[1] = responderType;
    std::ranges::copy(request, m_first.begin() + 2);
    std::ranges::copy(response, m_first.begin() + 9);
    for (std::size_t i = 0; i < 6; ++i) {
        m_second[i] = static_cast<std::uint8_t>(responder >> (8 * i));
        m_second[6 + i] = static_cast<std::uint8_t>(initiator >> (8 * i));
    }
}

Block Confirmation::Confirm(const Block& key, const Block& random) const {
    const Cipher cipher(key);
    return cipher.Encrypt(Differing(cipher.Encrypt(Differing(random, m_first)), m_second));
}

Block Confirmation::Random(const Block& key, const Block& confirm) const {
    const Cipher cipher(key);
    return Differing(cipher.Decrypt(Differing(cipher.Decrypt(confirm), m_second)), m_first);
}

std::optional<std::uint32_t> Confirmation::Passkey(const Block& confirm, const Block& random) const {
    for (std::uint32_t passkey = 0; passkey < 1'000'000; ++passkey)
        if (Confirm(KeyOf(passkey), random) == confirm) return passkey;
    return std::nullopt;
}

Block KeyOf(std::uint32_t passkey) {
    Block key{};
    for (std::size_t i = 0; i < sizeof(passkey); ++i) key[i] = static_cast<std::uint8_t>(passkey >> (8 * i));
    return key;
}

void RandomBytes(std::span<std::uint8_t> out) {
    // Never hand out what happened to be in the buffer: no randomness, no answer.
    if (!BCRYPT_SUCCESS(BCryptGenRandom(nullptr, out.data(), static_cast<ULONG>(out.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG)))
        throw std::runtime_error("BCryptGenRandom failed");
}

}  // namespace WM::Bt
