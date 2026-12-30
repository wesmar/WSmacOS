// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "support/Signature.h"
#include "support/Common.h"
#include "support/Handle.h"
#include "support/Sha256.h"
#include <SoftPub.h>
#include <WinTrust.h>
#include <optional>
#include <string>

#pragma comment(lib, "wintrust.lib")
#pragma comment(lib, "crypt32.lib")

namespace WM::Signature {
namespace {

// The name on the certificate, which a renewed one keeps, and the key of the authority above it: a name alone
// anybody could use.
struct Signer {
    std::wstring name;
    Sha256::Digest root{};
    bool operator==(const Signer&) const = default;
};

std::optional<Signer> SignerOf(const std::filesystem::path& path, HANDLE handle) {
    WINTRUST_FILE_INFO file{.cbStruct = sizeof file, .pcwszFilePath = path.c_str(), .hFile = handle};
    WINTRUST_DATA data{
        .cbStruct = sizeof data,
        .dwUIChoice = WTD_UI_NONE,
        .fdwRevocationChecks = WTD_REVOKE_NONE,
        .dwUnionChoice = WTD_CHOICE_FILE,
        .pFile = &file,
        .dwStateAction = WTD_STATEACTION_VERIFY,
        .dwProvFlags = WTD_CACHE_ONLY_URL_RETRIEVAL};
    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    const HWND nobody = static_cast<HWND>(INVALID_HANDLE_VALUE);
    const ScopeExit close([&] {
        data.dwStateAction = WTD_STATEACTION_CLOSE;
        WinVerifyTrust(nobody, &action, &data);
    });
    if (WinVerifyTrust(nobody, &action, &data) != ERROR_SUCCESS) return std::nullopt;
    CRYPT_PROVIDER_DATA* provider = WTHelperProvDataFromStateData(data.hWVTStateData);
    const CRYPT_PROVIDER_SGNR* signer = provider ? WTHelperGetProvSignerFromChain(provider, 0, FALSE, 0) : nullptr;
    if (!signer || !signer->csCertChain) return std::nullopt;
    wchar_t name[256]{};
    CertGetNameStringW(signer->pasCertChain[0].pCert, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, nullptr, name, static_cast<DWORD>(std::size(name)));
    const CRYPT_BIT_BLOB& key = signer->pasCertChain[signer->csCertChain - 1].pCert->pCertInfo->SubjectPublicKeyInfo.PublicKey;
    Sha256 hash;
    hash.Update({key.pbData, key.cbData});
    return Signer{name, hash.Finish()};
}

const std::optional<Signer>& Own() {
    static const std::optional<Signer> own = SignerOf(ModulePath(), nullptr);
    return own;
}

}  // namespace

bool Signed() { return Own().has_value(); }

bool FromOurPublisher(const std::filesystem::path& file, HANDLE handle) { return Own() && SignerOf(file, handle) == Own(); }

}  // namespace WM::Signature
