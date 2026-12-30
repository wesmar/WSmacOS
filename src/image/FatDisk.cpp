// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "image/FatDisk.h"
#include "image/RawDisk.h"
#include "support/Handle.h"
#include "support/Text.h"
#include <objbase.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <map>
#include <memory>
#include <set>

namespace WM::Image {
namespace {

using Bytes = std::vector<std::uint8_t>;

constexpr std::uint64_t kSector = 512, kStart = 2048;      // the partition begins at 1 MiB
constexpr std::uint32_t kReserved = 32, kEntries = 128, kEntryBytes = 128;
constexpr std::uint64_t kSpare = 16ull << 20;              // left free on the partition
constexpr std::uint32_t kFewestClusters = 66'000;          // with less than 65525 it would not be FAT32
constexpr std::uint32_t kEnd = 0x0FFFFFFF;                 // ends a chain of clusters
constexpr std::size_t kSlot = 32, kLongPart = 13;          // one entry of a directory, the characters of a long name in it
constexpr GUID kSystemPartition{0xC12A7328, 0xF81F, 0x11D2, {0xBA, 0x4B, 0x00, 0xA0, 0xC9, 0x3E, 0xC9, 0x3B}};

template <class T>
void Put(std::span<std::uint8_t> bytes, std::size_t at, T value) {
    std::memcpy(bytes.data() + at, &value, sizeof value);
}

std::uint32_t Crc32(std::span<const std::uint8_t> data) {
    std::uint32_t crc = ~0u;
    for (const std::uint8_t byte : data) {
        crc ^= byte;
        for (int bit = 0; bit < 8; ++bit) crc = crc >> 1 ^ (crc & 1 ? 0xEDB88320u : 0);
    }
    return ~crc;
}

struct Node {
    std::map<std::string, Node> inside;  // of a directory
    const DiskFile* file = nullptr;
    std::uint64_t bytes = 0;
    std::uint32_t cluster = 0, clusters = 0;
    bool directory() const noexcept { return !file; }
};

std::uint64_t Slots(const std::string& name) { return 1 + (name.size() + kLongPart - 1) / kLongPart; }

// The name of eight and three characters that goes with a long one; nothing of ours is ever looked up by it.
std::array<char, 11> ShortName(const std::string& name, std::set<std::string>& taken) {
    const auto keep = [](std::string_view text, std::size_t most) {
        std::string out;
        for (const char c : text)
            if (out.size() < most && ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')))
                out += static_cast<char>(c >= 'a' ? c - 32 : c);
        return out;
    };
    const std::size_t dot = name.rfind('.');
    const std::string base = keep(name.substr(0, dot), 5), extension = dot == name.npos ? std::string() : keep(name.substr(dot + 1), 3);
    for (int n = 1;; ++n) {
        const std::string tail = "~" + std::to_string(n), whole = base.substr(0, 8 - tail.size()) + tail;
        if (!taken.insert(whole + "." + extension).second) continue;
        std::array<char, 11> out;
        out.fill(' ');
        std::ranges::copy(whole, out.begin());
        std::ranges::copy(extension, out.begin() + 8);
        return out;
    }
}

struct Stamp {
    WORD date = 0, time = 0;
};

void AddSlot(Bytes& out, std::span<const char, 11> name, std::uint8_t attributes, const Node& node, Stamp stamp) {
    std::array<std::uint8_t, kSlot> slot{};
    std::memcpy(slot.data(), name.data(), name.size());
    slot[11] = attributes;
    Put(slot, 14, stamp.time);
    Put(slot, 16, stamp.date);
    Put(slot, 18, stamp.date);
    Put(slot, 20, static_cast<std::uint16_t>(node.cluster >> 16));
    Put(slot, 22, stamp.time);
    Put(slot, 24, stamp.date);
    Put(slot, 26, static_cast<std::uint16_t>(node.cluster));
    Put(slot, 28, node.directory() ? 0u : static_cast<std::uint32_t>(node.bytes));
    out.insert(out.end(), slot.begin(), slot.end());
}

void AddName(Bytes& out, const std::string& name, const Node& node, std::set<std::string>& taken, Stamp stamp) {
    const auto alias = ShortName(name, taken);
    std::uint8_t sum = 0;
    for (const char c : alias) sum = static_cast<std::uint8_t>((sum >> 1 | sum << 7) + static_cast<std::uint8_t>(c));
    const std::size_t parts = Slots(name) - 1;
    for (std::size_t part = parts; part--;) {  // the last part of the name comes first
        std::array<std::uint8_t, kSlot> slot{};
        slot[0] = static_cast<std::uint8_t>((part + 1) | (part + 1 == parts ? 0x40 : 0));
        slot[11] = 0x0F;
        slot[13] = sum;
        for (std::size_t i = 0; i < kLongPart; ++i) {
            const std::size_t from = part * kLongPart + i, at = i < 5 ? 1 + i * 2 : i < 11 ? 14 + (i - 5) * 2 : 28 + (i - 11) * 2;
            Put(slot, at, static_cast<std::uint16_t>(from < name.size() ? static_cast<std::uint8_t>(name[from]) : from == name.size() ? 0 : 0xFFFF));
        }
        out.insert(out.end(), slot.begin(), slot.end());
    }
    AddSlot(out, alias, node.directory() ? 0x10 : 0x20, node, stamp);
}

class Writer {
public:
    Writer(const std::filesystem::path& image, std::span<const std::uint8_t, 16> number) : m_image(image), m_number(number) {}

    Result<> Write(std::string_view label, std::span<const DiskFile> files) {
        if (auto r = Collect(files); !r) return r;
        const std::uint64_t perCluster = m_total + kSpare > (256ull << 20) ? 8 : 1;
        m_cluster = perCluster * kSector;
        Measure(m_root, true);
        std::uint32_t next = 2;
        Place(m_root, next, true);   // the directories stand together in front
        Place(m_root, next, false);
        const std::uint32_t clusters = std::max(kFewestClusters, next - 2 + static_cast<std::uint32_t>(kSpare / m_cluster));
        const std::uint32_t tableSectors = static_cast<std::uint32_t>(((clusters + 2ull) * 4 + kSector - 1) / kSector);
        const std::uint64_t data = kReserved + 2ull * tableSectors;
        constexpr std::uint64_t kUnit = (1u << 20) / kSector;
        const std::uint64_t partition = (data + clusters * perCluster + kUnit - 1) / kUnit * kUnit, disk = kStart + partition + kUnit;

        m_file.reset(CreateFileW(m_image.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (!m_file) return Error(m_image);
        SYSTEMTIME now{};
        FILETIME stamp{};
        GetSystemTime(&now);
        if (!SystemTimeToFileTime(&now, &stamp) || !FileTimeToDosDateTime(&stamp, &m_stamp.date, &m_stamp.time)) return Error(m_image);

        if (auto r = WritePartitions(disk, partition); !r) return r;
        if (auto r = WriteTables(label, clusters, perCluster, tableSectors, partition, next); !r) return r;
        m_data = (kStart + data) * kSector;
        if (auto r = WriteNode(m_root, 0, true, label); !r) return r;
        LARGE_INTEGER end;
        end.QuadPart = static_cast<LONGLONG>(disk * kSector);
        if (!SetFilePointerEx(m_file.get(), end, nullptr, FILE_BEGIN) || !SetEndOfFile(m_file.get())) return Error(m_image);
        m_file.reset();
        return MakeRawDisk(m_image);
    }

private:
    static std::unexpected<std::wstring> Error(const std::filesystem::path& file) { return Fail(ErrorText(file.wstring(), GetLastError())); }

    Result<> Collect(std::span<const DiskFile> files) {
        for (const DiskFile& file : files) {
            Node* at = &m_root;
            for (std::size_t from = 0; from <= file.path.size();) {
                const std::size_t to = std::min(file.path.find('/', from), file.path.size());
                at = &at->inside[file.path.substr(from, to - from)];
                from = to + 1;
            }
            at->file = &file;
            if (const auto* bytes = std::get_if<Bytes>(&file.content)) at->bytes = bytes->size();
            else {
                std::error_code error;
                const auto& source = std::get<std::filesystem::path>(file.content);
                at->bytes = std::filesystem::file_size(source, error);
                if (error) return Fail(ErrorText(source.wstring(), static_cast<unsigned long>(error.value())));
            }
            if (at->bytes > 0xFFFFFFFFull) return Fail(ErrorText(m_image.wstring(), ERROR_FILE_TOO_LARGE));
            m_total += at->bytes;
        }
        return {};
    }

    void Measure(Node& node, bool root) {
        if (node.directory()) {
            node.bytes = root ? kSlot : 2 * kSlot;  // the label, or the entries "." and ".."
            for (auto& [name, child] : node.inside) {
                node.bytes += Slots(name) * kSlot;
                Measure(child, false);
            }
        }
        node.clusters = static_cast<std::uint32_t>((node.bytes + m_cluster - 1) / m_cluster);
    }

    static void Place(Node& node, std::uint32_t& next, bool directories) {
        if (node.directory() == directories && node.clusters) {
            node.cluster = next;
            next += node.clusters;
        }
        for (auto& [name, child] : node.inside) Place(child, next, directories);
    }

    Result<> Write(std::uint64_t at, std::span<const std::uint8_t> bytes) {
        LARGE_INTEGER to;
        to.QuadPart = static_cast<LONGLONG>(at);
        DWORD done = 0;
        if (!SetFilePointerEx(m_file.get(), to, nullptr, FILE_BEGIN) ||
            !WriteFile(m_file.get(), bytes.data(), static_cast<DWORD>(bytes.size()), &done, nullptr))
            return Error(m_image);
        return {};
    }

    Result<> WritePartitions(std::uint64_t disk, std::uint64_t partition) {
        Bytes head(34 * kSector);
        head[446 + 4] = 0xEE;  // the old partition table says only that the disk is taken
        Put(head, 446 + 1, static_cast<std::uint32_t>(0x000200));
        head[446 + 4] = 0xEE;
        Put(head, 446 + 5, static_cast<std::uint16_t>(0xFFFF));
        head[446 + 7] = 0xFF;
        Put(head, 446 + 8, 1u);
        Put(head, 446 + 12, static_cast<std::uint32_t>(std::min<std::uint64_t>(disk - 1, 0xFFFFFFFF)));
        Put(head, 510, static_cast<std::uint16_t>(0xAA55));

        GUID partitionId{};
        if (FAILED(CoCreateGuid(&partitionId))) return Fail(ErrorText(L"CoCreateGuid", GetLastError()));
        const std::span table = std::span(head).subspan(2 * kSector, kEntries * kEntryBytes);
        Put(table, 0, kSystemPartition);
        Put(table, 16, partitionId);
        Put(table, 32, kStart);
        Put(table, 40, kStart + partition - 1);
        constexpr std::wstring_view kName = L"EFI System Partition";
        std::memcpy(table.data() + 56, kName.data(), kName.size() * sizeof(wchar_t));

        const auto header = [&](std::uint64_t self, std::uint64_t other, std::uint64_t entries) {
            Bytes sector(kSector);
            std::memcpy(sector.data(), "EFI PART", 8);
            Put(sector, 8, 0x0001'0000u);
            Put(sector, 12, 92u);
            Put(sector, 24, self);
            Put(sector, 32, other);
            Put(sector, 40, std::uint64_t{34});
            Put(sector, 48, disk - 34);
            std::ranges::copy(m_number, sector.begin() + 56);
            Put(sector, 72, entries);
            Put(sector, 80, kEntries);
            Put(sector, 84, kEntryBytes);
            Put(sector, 88, Crc32(table));
            Put(sector, 16, Crc32(std::span(sector).first(92)));
            return sector;
        };
        std::ranges::copy(header(1, disk - 1, 2), head.begin() + kSector);
        if (auto r = Write(0, head); !r) return r;
        Bytes tail(table.begin(), table.end());
        const Bytes last = header(disk - 1, 1, disk - 33);
        tail.insert(tail.end(), last.begin(), last.end());
        return Write((disk - 33) * kSector, tail);
    }

    Result<> WriteTables(
        std::string_view label, std::uint32_t clusters, std::uint64_t perCluster, std::uint32_t tableSectors, std::uint64_t partition, std::uint32_t next) {
        Bytes head((kReserved + 2ull * tableSectors) * kSector);
        const std::span boot = std::span(head).first(kSector);
        constexpr std::array<std::uint8_t, 11> kJump{0xEB, 0x58, 0x90, 'M', 'S', 'D', 'O', 'S', '5', '.', '0'};
        std::ranges::copy(kJump, boot.begin());
        Put(boot, 11, static_cast<std::uint16_t>(kSector));
        boot[13] = static_cast<std::uint8_t>(perCluster);
        Put(boot, 14, static_cast<std::uint16_t>(kReserved));
        boot[16] = 2;
        boot[21] = 0xF8;
        Put(boot, 24, static_cast<std::uint16_t>(63));
        Put(boot, 26, static_cast<std::uint16_t>(255));
        Put(boot, 28, static_cast<std::uint32_t>(kStart));
        Put(boot, 32, static_cast<std::uint32_t>(partition));
        Put(boot, 36, tableSectors);
        Put(boot, 44, 2u);
        Put(boot, 48, static_cast<std::uint16_t>(1));
        Put(boot, 50, static_cast<std::uint16_t>(6));
        boot[64] = 0x80;
        boot[66] = 0x29;
        Put(boot, 67, static_cast<std::uint32_t>(m_stamp.date) << 16 | m_stamp.time);
        const auto name = Label(label);
        std::ranges::copy(name, boot.begin() + 71);
        std::memcpy(boot.data() + 82, "FAT32   ", 8);
        Put(boot, 510, static_cast<std::uint16_t>(0xAA55));
        const std::span info = std::span(head).subspan(kSector, kSector);
        Put(info, 0, 0x41615252u);
        Put(info, 484, 0x61417272u);
        Put(info, 488, clusters - (next - 2));
        Put(info, 492, next);
        Put(info, 508, 0xAA550000u);
        std::ranges::copy(std::span(head).first(2 * kSector), head.begin() + 6 * kSector);

        const std::span table = std::span(head).subspan(kReserved * kSector, tableSectors * kSector);
        Put(table, 0, 0x0FFFFFF8u);
        Put(table, 4, kEnd);
        Chain(m_root, table);
        std::ranges::copy(table, head.begin() + static_cast<std::ptrdiff_t>((kReserved + tableSectors) * kSector));
        return Write(kStart * kSector, head);
    }

    static void Chain(const Node& node, std::span<std::uint8_t> table) {
        for (std::uint32_t i = 0; i < node.clusters; ++i) Put(table, (node.cluster + i) * 4ull, i + 1 == node.clusters ? kEnd : node.cluster + i + 1);
        for (const auto& [name, child] : node.inside) Chain(child, table);
    }

    static std::array<char, 11> Label(std::string_view label) {
        std::array<char, 11> name;
        name.fill(' ');
        std::ranges::copy(label.substr(0, name.size()), name.begin());
        return name;
    }

    // `parent`: the first cluster of the directory above; the root stands there as 0.
    Result<> WriteNode(const Node& node, std::uint32_t parent, bool root, std::string_view label) {
        const std::uint64_t at = m_data + (node.cluster - 2ull) * m_cluster;
        if (!node.directory()) return node.clusters ? Fill(node, at) : Result<>{};
        Bytes entries;
        std::set<std::string> taken;
        if (root) AddSlot(entries, Label(label), 0x08, Node{}, m_stamp);
        else {
            Node above;
            above.cluster = parent;
            AddSlot(entries, std::to_array({'.', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' '}), 0x10, node, m_stamp);
            AddSlot(entries, std::to_array({'.', '.', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' '}), 0x10, above, m_stamp);
        }
        for (const auto& [name, child] : node.inside) AddName(entries, name, child, taken, m_stamp);
        entries.resize(node.clusters * m_cluster);
        if (auto r = Write(at, entries); !r) return r;
        for (const auto& [name, child] : node.inside)
            if (auto r = WriteNode(child, root ? 0 : node.cluster, false, label); !r) return r;
        return {};
    }

    Result<> Fill(const Node& node, std::uint64_t at) {
        if (const auto* bytes = std::get_if<Bytes>(&node.file->content)) return Write(at, *bytes);
        const auto& source = std::get<std::filesystem::path>(node.file->content);
        const FileHandle in(CreateFileW(source.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
        if (!in) return Error(source);
        Bytes buffer(static_cast<std::size_t>(std::min<std::uint64_t>(node.bytes, 8u << 20)));
        for (std::uint64_t done = 0; done < node.bytes;) {
            DWORD read = 0;
            if (!ReadFile(in.get(), buffer.data(), static_cast<DWORD>(std::min<std::uint64_t>(buffer.size(), node.bytes - done)), &read, nullptr))
                return Error(source);
            if (!read) return Fail(ErrorText(source.wstring(), ERROR_HANDLE_EOF));
            if (auto r = Write(at + done, std::span(buffer).first(read)); !r) return r;
            done += read;
        }
        return {};
    }

    const std::filesystem::path& m_image;
    std::span<const std::uint8_t, 16> m_number;
    FileHandle m_file;
    Node m_root;
    Stamp m_stamp;
    std::uint64_t m_total = 0, m_cluster = 0, m_data = 0;
};

}  // namespace

Result<> WriteFatDisk(const std::filesystem::path& image, std::string_view label, std::span<const std::uint8_t, 16> number, std::span<const DiskFile> files) {
    return Writer(image, number).Write(label, files);
}

}  // namespace WM::Image
