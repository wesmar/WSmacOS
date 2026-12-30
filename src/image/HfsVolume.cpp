// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "image/HfsVolume.h"
#include <bcrypt.h>
#include <algorithm>
#include <bit>
#include <cstring>
#include <format>

#pragma comment(lib, "bcrypt.lib")

namespace WM::Image {
namespace {

using View = std::span<const std::uint8_t>;

struct Strange {};  // not what this is written for

constexpr std::uint16_t kSignature = 0x482B, kExact = 0x4858, kFolder = 1, kFile = 2;  // "H+"; "HX", where capital letters count
constexpr std::uint32_t kTop = 2;
constexpr std::size_t kHeader = 1024, kHeaderBytes = 512, kCatalog = 272, kOwnNumber = 104, kFileContents = 88, kPlaces = 8;
constexpr std::uint64_t kMost = 1u << 30;

template <class T>
T Big(View bytes, std::uint64_t at) {
    if (at > bytes.size() || bytes.size() - at < sizeof(T)) throw Strange{};
    T value;
    std::memcpy(&value, bytes.data() + at, sizeof value);
    return std::byteswap(value);
}

std::vector<std::uint8_t> ReadAll(const Shared& disk, std::vector<Piece> pieces) {
    const ReadablePieces all(disk, std::move(pieces));
    if (all.size() > kMost) throw Strange{};
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(all.size()));
    if (!all.Read(0, bytes)) throw Strange{};
    return bytes;
}

// macOS makes the number of such a volume from the eight bytes that it has of its own.
std::string NumberOf(View own) {
    std::uint8_t text[24]{0xB3, 0xE2, 0x0F, 0x39, 0xF2, 0x92, 0x11, 0xD6, 0x97, 0xA4, 0x00, 0x30, 0x65, 0x43, 0xEC, 0xAC}, b[16]{};
    std::ranges::copy(own, text + 16);
    if (BCryptHash(BCRYPT_MD5_ALG_HANDLE, nullptr, 0, text, sizeof(text), b, sizeof(b)) < 0) throw Strange{};
    b[6] = static_cast<std::uint8_t>((b[6] & 0x0F) | 0x30);
    b[8] = static_cast<std::uint8_t>((b[8] & 0x3F) | 0x80);
    return std::format(
        "{:02X}{:02X}{:02X}{:02X}-{:02X}{:02X}-{:02X}{:02X}-{:02X}{:02X}-{:02X}{:02X}{:02X}{:02X}{:02X}{:02X}", b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7],
        b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
}

}  // namespace

std::optional<HfsVolume> HfsVolume::Open(Shared disk, std::uint64_t at) {
    try {
        std::vector<std::uint8_t> header(kHeaderBytes);
        if (!disk->Read(at + kHeader, header) || (Big<std::uint16_t>(header, 0) != kSignature && Big<std::uint16_t>(header, 0) != kExact)) return std::nullopt;
        const std::uint64_t block = Big<std::uint32_t>(header, 40);
        // A file whose size and places stand there; one with more than eight places cannot be read here.
        const auto places = [&](View from, std::size_t where) {
            std::vector<Piece> all;
            std::uint64_t left = Big<std::uint64_t>(from, where);
            for (std::size_t i = 0; i < kPlaces && left; ++i) {
                const std::uint64_t size = std::min(left, Big<std::uint32_t>(from, where + 20 + i * 8) * block);
                all.push_back({at + Big<std::uint32_t>(from, where + 16 + i * 8) * block, size});
                left -= size;
            }
            if (left) all.clear();
            return all;
        };
        HfsVolume volume;
        volume.m_disk = disk;
        volume.m_id = NumberOf(View(header).subspan(kOwnNumber, 8));

        const auto catalog = ReadAll(disk, places(header, kCatalog));
        const std::size_t size = Big<std::uint16_t>(catalog, 32);
        std::size_t left = size ? catalog.size() / size : 0;
        for (std::uint32_t node = Big<std::uint32_t>(catalog, 24); node; --left) {
            if (!left || (node + 1ull) * size > catalog.size()) return std::nullopt;
            const View here = View(catalog).subspan(node * size, size);
            for (std::size_t i = 0, count = Big<std::uint16_t>(here, 10); i < count; ++i) {
                const std::size_t key = Big<std::uint16_t>(here, size - 2 * (i + 1)), letters = Big<std::uint16_t>(here, key + 6),
                                  record = key + 2 + Big<std::uint16_t>(here, key);
                if (record >= size) return std::nullopt;
                const auto kind = Big<std::uint16_t>(here, record);
                if (kind != kFolder && kind != kFile) continue;
                std::wstring name(letters, L'\0');
                for (std::size_t k = 0; k < letters; ++k) name[k] = static_cast<wchar_t>(Big<std::uint16_t>(here, key + 8 + 2 * k));
                volume.m_entries.try_emplace(
                    {Big<std::uint32_t>(here, key + 2), ToUtf8(name)},
                    Entry{kind == kFolder, Big<std::uint32_t>(here, record + 8), kind == kFile ? places(here, record + kFileContents) : std::vector<Piece>()});
            }
            node = Big<std::uint32_t>(here, 0);
        }
        return volume;
    } catch (const Strange&) {
        return std::nullopt;
    }
}

const HfsVolume::Entry* HfsVolume::Walk(std::string_view path) const {
    for (std::uint32_t folder = kTop;;) {
        const std::size_t slash = std::min(path.find('/'), path.size());
        const auto found = m_entries.find({folder, std::string(path.substr(0, slash))});
        if (found == m_entries.end()) return nullptr;
        if (slash == path.size()) return &found->second;
        if (!found->second.folder) return nullptr;
        folder = found->second.id;
        path.remove_prefix(slash + 1);
    }
}

std::vector<HfsVolume::Name> HfsVolume::List(std::string_view folder) const {
    const Entry* const entry = folder.empty() ? nullptr : Walk(folder);
    if (!folder.empty() && (!entry || !entry->folder)) return {};
    const std::uint32_t id = entry ? entry->id : kTop;
    std::vector<Name> names;
    for (auto at = m_entries.lower_bound({id, std::string()}); at != m_entries.end() && at->first.first == id; ++at)
        names.push_back({at->first.second, at->second.folder});
    return names;
}

std::optional<std::vector<Piece>> HfsVolume::Find(std::string_view file) const {
    const Entry* const entry = Walk(file);
    return entry && !entry->folder && !entry->pieces.empty() ? std::optional(entry->pieces) : std::nullopt;
}

std::optional<std::vector<std::uint8_t>> HfsVolume::Read(std::string_view file) const {
    const auto pieces = Find(file);
    if (!pieces) return std::nullopt;
    try {
        return ReadAll(m_disk, *pieces);
    } catch (const Strange&) {
        return std::nullopt;
    }
}

}  // namespace WM::Image
