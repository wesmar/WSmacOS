// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "support/Sha256.h"
#include <Windows.h>
#include <bcrypt.h>

#pragma comment(lib, "bcrypt.lib")

namespace WM {

Sha256::Sha256() {
    if (!BCRYPT_SUCCESS(BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE, &m_hash, nullptr, 0, nullptr, 0, BCRYPT_HASH_REUSABLE_FLAG))) m_hash = nullptr;
}

Sha256::~Sha256() {
    if (m_hash) BCryptDestroyHash(m_hash);
}

void Sha256::Update(std::span<const std::uint8_t> data) {
    if (m_hash && !BCRYPT_SUCCESS(BCryptHashData(m_hash, const_cast<PUCHAR>(data.data()), static_cast<ULONG>(data.size()), 0))) {
        BCryptDestroyHash(m_hash);
        m_hash = nullptr;
    }
}

Sha256::Digest Sha256::Finish() {
    Digest digest{};
    if (m_hash && !BCRYPT_SUCCESS(BCryptFinishHash(m_hash, digest.data(), static_cast<ULONG>(digest.size()), 0))) digest = {};
    return digest;
}

}  // namespace WM
