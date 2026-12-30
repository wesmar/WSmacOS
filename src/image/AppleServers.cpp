// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "image/AppleServers.h"
#include "support/Handle.h"
#include "support/Plist.h"
#include "support/Sha256.h"
#include "support/Text.h"
#include <bcrypt.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <cstring>
#include <format>
#include <map>

namespace WM::Image {
namespace {

constexpr const wchar_t* kCatalog = L"https://swscan.apple.com/content/catalogs/others/index-26-15-14-13-12-10.16-10.15-10.14-10.13-10.12-10.11-10.10-10.9-"
                                    L"mountainlion-lion-snowleopard-leopard.merged-1.sucatalog";
constexpr const wchar_t* kRecovery = L"https://osrecovery.apple.com/";
constexpr const wchar_t* kRecoveryAgent = L"User-Agent: InternetRecovery/1.0\r\nContent-Type: text/plain\r\n";
constexpr const char* kBoard = "Mac-CFF7D910A743CAAF";  // iMac20,1
constexpr std::size_t kSmall = 4u << 20, kCatalogLimit = 64u << 20;
constexpr int kAttempts = 5;
// The key with which the firmware of a Mac checks the same list: RSA, 2048 bits, exponent 65537.
constexpr std::array<std::uint8_t, 256> kAppleKey{
    0xC3, 0xE7, 0x48, 0xCA, 0xD9, 0xCD, 0x38, 0x43, 0x29, 0xE1, 0x0E, 0x25, 0xA9, 0x1E, 0x43, 0xE1, 0xA7, 0x62, 0xFF, 0x52, 0x9A, 0xDE, 0x57, 0x8C, 0x93, 0x5B,
    0xDD, 0xF9, 0xB1, 0x3F, 0x21, 0x79, 0xD4, 0x85, 0x5E, 0x6F, 0xC8, 0x9E, 0x9E, 0x29, 0xCA, 0x12, 0x51, 0x7D, 0x17, 0xDF, 0xA1, 0xED, 0xCE, 0x0B, 0xEB, 0xF0,
    0xEA, 0x7B, 0x46, 0x1F, 0xFE, 0x61, 0xD9, 0x4E, 0x2B, 0xDF, 0x72, 0xC1, 0x96, 0xF8, 0x9A, 0xCD, 0x35, 0x36, 0xB6, 0x44, 0x06, 0x40, 0x14, 0xDA, 0xE2, 0x5A,
    0x15, 0xDB, 0x6B, 0xB0, 0x85, 0x2E, 0xCB, 0xD1, 0x20, 0x91, 0x63, 0x18, 0xD1, 0xCC, 0xDE, 0xA3, 0xC8, 0x4C, 0x92, 0xED, 0x74, 0x3F, 0xC1, 0x76, 0xD0, 0xBA,
    0xCA, 0x92, 0x0D, 0x3F, 0xCF, 0x31, 0x58, 0xAF, 0xF7, 0x31, 0xF8, 0x8C, 0xE0, 0x62, 0x31, 0x82, 0xA8, 0xED, 0x67, 0xE6, 0x50, 0x51, 0x5F, 0x75, 0x74, 0x59,
    0x09, 0xF0, 0x7D, 0x41, 0x5F, 0x55, 0xFC, 0x15, 0xA3, 0x56, 0x54, 0xD1, 0x18, 0xC5, 0x5A, 0x46, 0x2D, 0x37, 0xA3, 0xAC, 0xDA, 0x08, 0x61, 0x2F, 0x3F, 0x3F,
    0x65, 0x71, 0x76, 0x1E, 0xFC, 0xCB, 0xCC, 0x29, 0x9A, 0xEE, 0x99, 0xB3, 0xA4, 0xFD, 0x62, 0x12, 0xCC, 0xFF, 0xF5, 0xEF, 0x37, 0xA2, 0xC3, 0x34, 0xE8, 0x71,
    0x19, 0x1F, 0x7E, 0x1C, 0x31, 0x96, 0x0E, 0x01, 0x0A, 0x54, 0xE8, 0x6F, 0xA3, 0xF6, 0x2E, 0x6D, 0x69, 0x05, 0xE1, 0xCD, 0x57, 0x73, 0x24, 0x10, 0xA3, 0xEB,
    0x0C, 0x6B, 0x4D, 0xEF, 0xDA, 0xBE, 0x9F, 0x59, 0xBF, 0x16, 0x18, 0x75, 0x8C, 0x75, 0x1C, 0xD5, 0x6C, 0xEF, 0x85, 0x1D, 0x1C, 0x0E, 0xAA, 0x1C, 0x55, 0x8E,
    0x37, 0xAC, 0x10, 0x8D, 0xA9, 0x08, 0x98, 0x63, 0xD2, 0x0E, 0x2E, 0x7E, 0x4B, 0xF4, 0x75, 0xEC, 0x66, 0xFE, 0x6B, 0x3E, 0xFD, 0xCF};

std::uint64_t Number(std::string_view text) {
    std::uint64_t value = 0;
    std::from_chars(text.data(), text.data() + text.size(), value);
    return value;
}

// The value of a key in the installer's description, which is not a property list as a whole.
std::string Said(std::string_view text, std::string_view key) {
    const std::size_t at = text.find(std::format("<key>{}</key>", key));
    const std::size_t from = at == text.npos ? at : text.find("<string>", at), to = from == text.npos ? from : text.find('<', from + 8);
    return to == text.npos ? std::string() : std::string(text.substr(from + 8, to - from - 8));
}

// "26.7.5" as one number that can be compared.
std::uint64_t Rank(std::string_view version) {
    std::uint64_t rank = 0;
    for (int i = 0; i < 3; ++i) {
        rank = rank << 16 | (Number(version) & 0xFFFF);
        const std::size_t dot = version.find('.');
        version = dot == version.npos ? std::string_view() : version.substr(dot + 1);
    }
    return rank;
}

std::string RandomHex(std::size_t digits) {
    std::string text;
    while (text.size() < digits) {
        std::uint8_t byte = 0;
        (void)BCryptGenRandom(nullptr, &byte, 1, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
        text += std::format("{:02X}", byte);
    }
    return text.substr(0, digits);
}

bool SignedByApple(const Sha256::Digest& digest, std::string_view signature) {
    std::array<std::uint8_t, sizeof(BCRYPT_RSAKEY_BLOB) + 3 + kAppleKey.size()> blob{};
    const BCRYPT_RSAKEY_BLOB head{BCRYPT_RSAPUBLIC_MAGIC, 2048, 3, static_cast<ULONG>(kAppleKey.size()), 0, 0};
    std::memcpy(blob.data(), &head, sizeof head);
    blob[sizeof head] = blob[sizeof head + 2] = 1;
    std::ranges::copy(kAppleKey, blob.begin() + sizeof head + 3);
    std::vector<std::uint8_t> number(signature.rbegin(), signature.rend());  // stored with its lowest byte first
    BCRYPT_KEY_HANDLE key = nullptr;
    if (!BCRYPT_SUCCESS(BCryptImportKeyPair(BCRYPT_RSA_ALG_HANDLE, nullptr, BCRYPT_RSAPUBLIC_BLOB, &key, blob.data(), static_cast<ULONG>(blob.size()), 0)))
        return false;
    BCRYPT_PKCS1_PADDING_INFO padding{BCRYPT_SHA256_ALGORITHM};
    const bool good = BCRYPT_SUCCESS(BCryptVerifySignature(
        key, &padding, const_cast<PUCHAR>(digest.data()), static_cast<ULONG>(digest.size()), number.data(), static_cast<ULONG>(number.size()),
        BCRYPT_PAD_PKCS1));
    BCryptDestroyKey(key);
    return good;
}

// Apple's list: a header, the size and the SHA-256 of each part, then a signature or a plain hash.
Result<std::vector<Net::Chunk>> ReadChecksums(std::string_view raw, bool trusted) {
    const auto number = [&]<class T>(std::size_t at, T value) {
        if (at + sizeof value <= raw.size()) std::memcpy(&value, raw.data() + at, sizeof value);
        return value;
    };
    constexpr std::size_t kEntry = 36;
    const std::uint64_t count = number(12, std::uint64_t{}), at = number(20, std::uint64_t{});
    if (!raw.starts_with("CNKL") || number(8, std::uint16_t{}) != 0x0101 || !count || at > raw.size() || count > (raw.size() - at) / kEntry)
        return Fail(Text::Get(IDS_CHECKSUMS));
    const std::size_t end = static_cast<std::size_t>(at + count * kEntry);
    if (number(10, std::uint8_t{}) == 1) {
        Sha256 hash;
        hash.Update({reinterpret_cast<const std::uint8_t*>(raw.data()), end});
        trusted = SignedByApple(hash.Finish(), raw.substr(end));
    }
    if (!trusted) return Fail(Text::Get(IDS_NOT_SIGNED));
    std::vector<Net::Chunk> chunks(static_cast<std::size_t>(count));
    for (std::size_t i = 0; i < chunks.size(); ++i) {
        chunks[i].bytes = number(static_cast<std::size_t>(at) + i * kEntry, std::uint32_t{});
        std::memcpy(chunks[i].sha256.data(), raw.data() + at + i * kEntry + 4, chunks[i].sha256.size());
        if (!chunks[i].bytes || chunks[i].bytes > (256u << 20)) return Fail(Text::Get(IDS_CHECKSUMS));
    }
    return chunks;
}

}  // namespace

Result<Source> FindInstaller(std::uint32_t major, std::stop_token stop) {
    const auto catalog = Net::Fetch({kCatalog, {}, {}}, kCatalogLimit, stop);
    if (!catalog) return Fail(catalog.error());
    Source best;
    std::uint64_t rank = 0;
    for (const auto& [id, product] : Plist::Parse(catalog->body)["Products"].items) {
        if (product["ExtendedMetaInfo"]["InstallAssistantPackageIdentifiers"].items.empty()) continue;
        const Plist& descriptions = product["Distributions"];
        const std::string& english = descriptions["English"].text.empty() ? descriptions["en"].text : descriptions["English"].text;
        const auto package = std::ranges::find_if(
            product["Packages"].items, [](const auto& item) { return item.second["URL"].text.ends_with("/InstallAssistant.pkg"); });
        if (english.empty() || package == product["Packages"].items.end() || package->second["IntegrityDataURL"].text.empty()) continue;
        const auto description = Net::Fetch({FromUtf8(english), {}, {}}, kSmall, stop);
        if (!description) return Fail(description.error());
        const std::string version = Said(description->body, "VERSION");
        if (Number(version) != major || Rank(version) <= rank || description->body.find("x86_64") == std::string::npos) continue;
        rank = Rank(version);
        best = {
            {FromUtf8(package->second["URL"].text), {}, {}},
            {FromUtf8(package->second["IntegrityDataURL"].text), {}, {}},
            Number(package->second["Size"].text),
            FromUtf8(version),
            FromUtf8(Said(description->body, "BUILD"))};
    }
    if (!rank) return Fail(Text::Format(IDS_NO_INSTALLER, major));
    return best;
}

Result<Source> FindRecovery(std::stop_token stop) {
    const auto session = Net::Fetch({kRecovery, kRecoveryAgent, {}}, kSmall, stop);
    if (!session) return Fail(session.error());
    const auto answer = Net::Fetch(
        {std::wstring(kRecovery) + L"InstallationPayload/RecoveryImage", std::format(L"{}Cookie: {}\r\n", kRecoveryAgent, session->cookie),
         std::format("cid={}\nsn=00000000000000000\nbid={}\nk={}\nfg={}\nos=latest", RandomHex(16), kBoard, RandomHex(64), RandomHex(64))},
        kSmall, stop);
    if (!answer) return Fail(answer.error());
    std::map<std::string, std::string, std::less<>> lines;  // "AU: address of the image" ...
    for (std::string_view left = answer->body; !left.empty();) {
        const std::string_view line = left.substr(0, left.find('\n'));
        if (const std::size_t colon = line.find(": "); colon != line.npos) lines.emplace(line.substr(0, colon), line.substr(colon + 2));
        left.remove_prefix(std::min(line.size() + 1, left.size()));
    }
    const auto request = [&](const char* address, const char* token) -> Net::Request {
        return {FromUtf8(lines[address]), std::format(L"User-Agent: InternetRecovery/1.0\r\nCookie: AssetToken={}\r\n", FromUtf8(lines[token])), {}, true};
    };
    Source source{.file = request("AU", "AT"), .checksums = request("CU", "CT")};
    if (source.file.url.empty() || source.checksums.url.empty()) return Fail(Text::Get(IDS_NO_RECOVERY));
    return source;
}

Result<> Load(const Source& source, const std::filesystem::path& file, const ProgressFn& progress, const LogFn& log, std::stop_token stop) {
    const auto list = Net::Fetch(source.checksums, kSmall, stop);
    if (!list) return Fail(list.error());
    const auto chunks = ReadChecksums(list->body, source.checksums.url.starts_with(L"https://"));
    if (!chunks) return Fail(chunks.error());
    if (auto r = Net::Download(source.file, file, *chunks, kAttempts, progress, log, stop); !r) return r;
    auto beside = file;
    beside.replace_extension(L".chunklist");
    const FileHandle out(CreateFileW(beside.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    DWORD written = 0;
    if (!out || !WriteFile(out.get(), list->body.data(), static_cast<DWORD>(list->body.size()), &written, nullptr))
        return Fail(ErrorText(beside.wstring(), GetLastError()));
    return {};
}

}  // namespace WM::Image
