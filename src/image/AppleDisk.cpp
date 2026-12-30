// WSmacOS © 2026 Marek Wesołowski - wesmar
// After Apple's "Apple File System Reference". Every block of the file system is checked before it is used.
#include "image/AppleDisk.h"
#include <algorithm>
#include <cstring>
#include <format>
#include <map>

namespace WM::Image {
namespace {

using Bytes = std::vector<std::uint8_t>;
using View = std::span<const std::uint8_t>;

struct Strange {};  // not what this is written for, or damaged

constexpr std::uint8_t kPartition[]{0xEF, 0x57, 0x34, 0x7C, 0, 0, 0xAA, 0x11, 0xAA, 0x11, 0, 0x30, 0x65, 0x43, 0xEC, 0xAC};
constexpr std::uint64_t kTopFolder = 2;
constexpr std::uint16_t kRoot = 1, kLeaf = 2, kFixed = 4, kOther = 0x18;  // of a node; the last ones: sealed volumes
constexpr std::uint64_t kInode = 3, kExtent = 8, kName = 9;  // kinds of records
constexpr std::size_t kNodeHead = 56, kTreeEnd = 40, kStreamField = 8;
constexpr std::uint32_t kCompressed = 0x20;
constexpr std::uint64_t kMostFile = 1ull << 30;
constexpr std::uint32_t kSectors[]{512, 4096};
constexpr std::uint32_t kMostVisits = 1u << 20, kMostBlocks = 1u << 14;  // a tree whose branches lead back to its root must end, too

template <class T>
T At(View bytes, std::uint64_t at) {
    if (at > bytes.size() || bytes.size() - at < sizeof(T)) throw Strange{};
    T value;
    std::memcpy(&value, bytes.data() + at, sizeof value);
    return value;
}

View Part(View bytes, std::uint64_t at, std::uint64_t size) {
    if (at > bytes.size() || bytes.size() - at < size) throw Strange{};
    return bytes.subspan(static_cast<std::size_t>(at), static_cast<std::size_t>(size));
}

View Part(View bytes, std::uint64_t at) { return Part(bytes, at, at > bytes.size() ? 0 : bytes.size() - at); }

std::string Text(View bytes) {
    const auto end = std::ranges::find(bytes, std::uint8_t{0});
    return {bytes.begin(), end};
}

std::string Number(View b) {
    return std::format(
        "{:02X}{:02X}{:02X}{:02X}-{:02X}{:02X}-{:02X}{:02X}-{:02X}{:02X}-{:02X}{:02X}{:02X}{:02X}{:02X}{:02X}", b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7],
        b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
}

// Fletcher's sum, of everything behind the sum itself.
bool Sound(View block) {
    constexpr std::uint64_t kModulus = 0xFFFFFFFF;
    std::uint64_t first = 0, second = 0;
    for (std::size_t at = 8; at < block.size(); at += 4) {
        first = (first + At<std::uint32_t>(block, at)) % kModulus;
        second = (second + first) % kModulus;
    }
    const std::uint64_t low = kModulus - (first + second) % kModulus, high = kModulus - (first + low) % kModulus;
    return At<std::uint64_t>(block, 0) == (high << 32 | low);
}

bool SameName(std::string_view a, std::string_view b) {
    const auto small = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; };
    return std::ranges::equal(a, b, {}, small, small);
}

}  // namespace

class AppleDisk::Container {
public:
    explicit Container(Shared disk) : m_disk(std::move(disk)) {
        FindPartition();
        Bytes first(4096);
        if (!m_disk->Read(m_begin, first) || At<std::uint32_t>(first, 32) != 'BSXN') throw Strange{};
        m_block = At<std::uint32_t>(first, 36);
        if (m_block < 4096 || m_block > 65536 || m_block & (m_block - 1)) throw Strange{};
        // The first block may be an old copy. The newest one is in a ring of blocks.
        const std::uint32_t count = At<std::uint32_t>(first, 104);
        const std::uint64_t ring = At<std::uint64_t>(first, 112);
        if (count > 0xFFFF) throw Strange{};
        std::uint64_t newest = 0;
        for (std::uint32_t i = 0; i < count; ++i) {
            Bytes block(m_block);
            if (!m_disk->Read(m_begin + (ring + i) * m_block, block) || At<std::uint32_t>(block, 32) != 'BSXN' || !Sound(block)) continue;
            if (const auto change = At<std::uint64_t>(block, 16); change > newest) {
                newest = change;
                m_top = std::move(block);
            }
        }
        if (m_top.empty()) throw Strange{};
    }

    std::vector<Volume> Volumes() const {
        std::vector<Volume> all;
        const std::uint64_t map = At<std::uint64_t>(m_top, 160);
        for (std::uint32_t i = 0; i < std::min(At<std::uint32_t>(m_top, 180), 100u); ++i) {
            const std::uint64_t id = At<std::uint64_t>(m_top, 184 + i * 8ull);
            if (!id) continue;
            const Bytes& block = Block(Resolve(map, id));
            if (At<std::uint32_t>(block, 32) != 'BSPA') throw Strange{};
            constexpr std::uint64_t kNamesHashed = 1 | 8, kOpen = 1;  // capital letters or accents make no difference there; not encrypted
            all.push_back(
                {.name = Text(Part(block, 704, 256)),
                 .id = Number(Part(block, 240, 16)),
                 .group = Number(Part(block, 1008, 16)),
                 .role = static_cast<Role>(At<std::uint16_t>(block, 964)),
                 .tree = At<std::uint64_t>(block, 136),
                 .map = At<std::uint64_t>(block, 128),
                 .hashed = (At<std::uint64_t>(block, 56) & kNamesHashed) != 0,
                 .encrypted = !(At<std::uint64_t>(block, 264) & kOpen)});
        }
        return all;
    }

    std::vector<Entry> Names(const Volume& volume, std::uint64_t folder) const {
        std::vector<Entry> all;
        Records(volume, folder, kName, [&](View key, View value) {
            const std::uint16_t kind = At<std::uint16_t>(value, 16) & 15;
            all.push_back({.name = Text(Part(key, volume.hashed ? 12 : 10)), .id = At<std::uint64_t>(value, 0), .folder = kind == 4, .link = kind == 10});
        });
        return all;
    }

    std::optional<Entry> Walk(const Volume& volume, std::string_view path) const {
        Entry here{.name = {}, .id = kTopFolder, .folder = true};
        while (!path.empty()) {
            const std::size_t slash = std::min(path.find('/'), path.size());
            const std::string_view name = path.substr(0, slash);
            path.remove_prefix(std::min(slash + 1, path.size()));
            if (name.empty()) continue;
            const std::vector<Entry> names = Names(volume, here.id);
            const auto found = std::ranges::find_if(names, [&](const Entry& entry) { return SameName(entry.name, name); });
            if (found == names.end()) return std::nullopt;
            here = *found;
        }
        return here;
    }

    std::vector<Piece> Pieces(const Volume& volume, std::uint64_t file) const {
        std::uint64_t size = 0, stream = 0;
        Records(volume, file, kInode, [&](View, View value) {
            if (At<std::uint32_t>(value, 68) & kCompressed) throw Strange{};
            stream = At<std::uint64_t>(value, 8);
            if (value.size() < 96) return;
            const std::uint32_t fields = At<std::uint16_t>(value, 92);
            std::uint64_t at = 96 + fields * 4ull;
            for (std::uint32_t i = 0; i < fields; ++i) {
                const std::uint64_t head = 96 + i * 4ull;
                if (At<std::uint8_t>(value, head) == kStreamField) size = At<std::uint64_t>(value, at);
                at += (At<std::uint16_t>(value, head + 2) + 7ull) & ~7ull;
            }
        });
        if (!stream) throw Strange{};
        std::vector<Piece> pieces;
        std::uint64_t known = 0;
        Records(volume, stream, kExtent, [&](View key, View value) {
            const std::uint64_t length = std::min(At<std::uint64_t>(value, 0) & 0x00FF'FFFF'FFFF'FFFF, size - known), block = At<std::uint64_t>(value, 8);
            if (At<std::uint64_t>(key, 8) != known && length) throw Strange{};
            if (!length) return;
            pieces.push_back({block ? m_begin + block * m_block : Piece::kNowhere, length});
            known += length;
        });
        if (known != size) throw Strange{};
        return pieces;
    }

    Bytes Contents(const Volume& volume, std::uint64_t file) const {
        const ReadablePieces source(m_disk, Pieces(volume, file));
        if (source.size() > kMostFile) throw Strange{};
        Bytes bytes(static_cast<std::size_t>(source.size()));
        if (!source.Read(0, bytes)) throw Strange{};
        return bytes;
    }

    [[nodiscard]] const std::array<std::uint8_t, 16>& id() const noexcept { return m_id; }

private:
    void FindPartition() {
        Bytes head(512);
        const auto found = std::ranges::find_if(
            kSectors, [&](std::uint32_t size) { return m_disk->Read(size, head) && std::memcmp(head.data(), "EFI PART", 8) == 0; });
        if (found == std::end(kSectors)) throw Strange{};
        const std::uint32_t sector = *found;
        std::ranges::copy(Part(head, 56, m_id.size()), m_id.begin());
        const std::uint32_t count = std::min(At<std::uint32_t>(head, 80), 128u), size = At<std::uint32_t>(head, 84);
        if (size < 128 || size > 4096) throw Strange{};
        Bytes table(count * static_cast<std::size_t>(size));
        if (!m_disk->Read(At<std::uint64_t>(head, 72) * sector, table)) throw Strange{};
        for (std::uint32_t i = 0; i < count; ++i) {
            const View entry = Part(table, i * std::uint64_t{size}, size);
            if (std::memcmp(entry.data(), kPartition, sizeof(kPartition)) != 0) continue;
            m_begin = At<std::uint64_t>(entry, 32) * sector;
            return;
        }
        throw Strange{};
    }

    const Bytes& Block(std::uint64_t place) const {
        const auto [found, fresh] = m_blocks.try_emplace(place);
        if (fresh) {
            if (m_blocks.size() > kMostBlocks) throw Strange{};
            Bytes block(m_block);
            if (!m_disk->Read(m_begin + place * m_block, block) || !Sound(block)) throw Strange{};
            found->second = std::move(block);
        }
        if (found->second.empty()) throw Strange{};
        return found->second;
    }

    // Shows `visit` every record whose key `order` calls 0; it is below 0 for the keys in front of those and above for
    // the ones behind. `place` says where the block with a number is.
    template <class Place, class Order, class Visit>
    void Search(std::uint64_t at, const Place& place, const Order& order, const Visit& visit, int depth = 0) const {
        const Bytes& node = Block(at);
        const auto flags = At<std::uint16_t>(node, 32);
        if (flags & kOther || depth > 12 || ++m_visits > kMostVisits) throw Strange{};
        const std::uint64_t table = kNodeHead + At<std::uint16_t>(node, 40), keys = table + At<std::uint16_t>(node, 42),
                            end = node.size() - (flags & kRoot ? kTreeEnd : 0);
        const std::uint32_t count = At<std::uint32_t>(node, 36);
        const bool leaf = (flags & kLeaf) != 0, fixed = (flags & kFixed) != 0;
        const auto record = [&](std::uint32_t i) {
            const std::uint64_t entry = table + i * (fixed ? 4ull : 8ull);
            const std::uint16_t key = At<std::uint16_t>(node, entry), value = At<std::uint16_t>(node, entry + (fixed ? 2 : 4));
            if (value > end) throw Strange{};
            // All trees with records of one size here map a number and a change to a place.
            const std::size_t keySize = fixed ? 16 : At<std::uint16_t>(node, entry + 2);
            std::size_t valueSize = 8;  // the number of the node below
            if (leaf) valueSize = fixed ? 16 : At<std::uint16_t>(node, entry + 6);
            return std::pair{Part(node, keys + key, keySize), Part(node, end - value, valueSize)};
        };
        for (std::uint32_t i = 0; i < count; ++i) {
            const auto [key, value] = record(i);
            const int where = order(key);
            if (where > 0) return;
            if (leaf) {
                if (where == 0) visit(key, value);
            } else if (i + 1 == count || order(record(i + 1).first) >= 0) {
                Search(place(At<std::uint64_t>(value, 0)), place, order, visit, depth + 1);
            }
        }
    }

    // Blocks that move with every change have a number, and a tree says where it is now.
    std::uint64_t Resolve(std::uint64_t map, std::uint64_t id) const {
        std::uint64_t place = 0;
        const auto order = [&](View key) { const auto one = At<std::uint64_t>(key, 0); return one < id ? -1 : one > id ? 1 : 0; };
        Search(
            At<std::uint64_t>(Block(map), 48), [](std::uint64_t block) { return block; }, order,
            [&](View, View value) { place = At<std::uint32_t>(value, 0) & 1 ? 0 : At<std::uint64_t>(value, 8); });
        if (!place) throw Strange{};
        return place;
    }

    template <class Visit>
    void Records(const Volume& volume, std::uint64_t id, std::uint64_t kind, const Visit& visit) const {
        const auto place = [&](std::uint64_t number) { return Resolve(volume.map, number); };
        const auto order = [&](View key) {
            const std::uint64_t head = At<std::uint64_t>(key, 0), one = head & 0x0FFF'FFFF'FFFF'FFFF, of = head >> 60;
            return one != id ? (one < id ? -1 : 1) : of != kind ? (of < kind ? -1 : 1) : 0;
        };
        Search(place(volume.tree), place, order, visit);
    }

    Shared m_disk;
    std::array<std::uint8_t, 16> m_id{};
    std::uint64_t m_begin = 0;
    std::uint32_t m_block = 0;
    Bytes m_top;
    mutable std::map<std::uint64_t, Bytes> m_blocks;
    mutable std::uint32_t m_visits = 0;
};

AppleDisk::AppleDisk(std::unique_ptr<Container> container) : m_container(std::move(container)), m_volumes(m_container->Volumes()) {}
AppleDisk::AppleDisk(AppleDisk&&) noexcept = default;
AppleDisk& AppleDisk::operator=(AppleDisk&&) noexcept = default;
AppleDisk::~AppleDisk() = default;

Result<AppleDisk> AppleDisk::Open(Shared disk, std::wstring_view name) {
    try {
        return AppleDisk(std::make_unique<Container>(std::move(disk)));
    } catch (const Strange&) {
        return Fail(ErrorText(name, ERROR_UNRECOGNIZED_VOLUME));
    }
}

const std::array<std::uint8_t, 16>& AppleDisk::id() const noexcept { return m_container->id(); }

const AppleDisk::Volume* AppleDisk::Find(Role role) const {
    const auto found = std::ranges::find(m_volumes, role, &Volume::role);
    return found == m_volumes.end() ? nullptr : &*found;
}

std::optional<std::vector<AppleDisk::Entry>> AppleDisk::List(const Volume& volume, std::string_view folder) const {
    try {
        const auto found = m_container->Walk(volume, folder);
        return found && found->folder ? std::optional(m_container->Names(volume, found->id)) : std::nullopt;
    } catch (const Strange&) {
        return std::nullopt;
    }
}

std::optional<std::vector<Piece>> AppleDisk::Find(const Volume& volume, std::string_view file) const {
    try {
        const auto found = m_container->Walk(volume, file);
        return found && !found->folder && !found->link ? std::optional(m_container->Pieces(volume, found->id)) : std::nullopt;
    } catch (const Strange&) {
        return std::nullopt;
    }
}

std::optional<std::vector<std::uint8_t>> AppleDisk::Read(const Volume& volume, std::string_view file) const {
    try {
        const auto found = m_container->Walk(volume, file);
        return found && !found->folder && !found->link ? std::optional(m_container->Contents(volume, found->id)) : std::nullopt;
    } catch (const Strange&) {
        return std::nullopt;
    }
}

}  // namespace WM::Image
