// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "image/VirtualDisk.h"
#include "support/Handle.h"
#include <initguid.h>
#include <virtdisk.h>
#include <algorithm>
#include <cstring>
#include <optional>

#pragma comment(lib, "virtdisk.lib")

namespace WM::Image {
namespace {

constexpr std::uint64_t kHeaders[]{0x10000, 0x20000}, kRegions = 0x30000;
constexpr std::uint32_t kPage = 4096, kRegionBytes = 0x10000;
constexpr GUID kBlockTable{0x2DC27766, 0xF623, 0x4200, {0x9D, 0x64, 0x11, 0x5E, 0x9B, 0xFD, 0x4A, 0x08}};
constexpr GUID kMetadata{0x8B7CA206, 0x4790, 0x4B9A, {0xB8, 0xFE, 0x57, 0x5F, 0x05, 0x0F, 0x88, 0x6E}};
constexpr GUID kFileParameters{0xCAA16737, 0xFA36, 0x4D43, {0xB3, 0xB6, 0x33, 0xF0, 0xAA, 0x44, 0xE7, 0x6B}};
constexpr GUID kDiskSize{0x2FA54224, 0xCD1B, 0x4876, {0xB2, 0x11, 0x5D, 0xBE, 0xD8, 0x3B, 0xF4, 0xB8}};
constexpr GUID kSectorSize{0x8141BF1D, 0xA96F, 0x4709, {0xBA, 0x47, 0xF2, 0x33, 0xA8, 0xFA, 0xAB, 0x5F}};
constexpr std::uint32_t kHasParent = 2;
constexpr std::uint64_t kPresent = 6, kStateMask = 7, kPlaceMask = ~0xF'FFFFull;

struct Header { char sign[4]; std::uint32_t check; std::uint64_t sequence; GUID written, dataWritten, log; };
struct Region { GUID id; std::uint64_t at; std::uint32_t size, required; };
struct Item { GUID id; std::uint32_t at, size, flags, reserved; };

template <class T>
std::optional<T> At(std::span<const std::uint8_t> bytes, std::uint64_t at) {
    if (at > bytes.size() || bytes.size() - at < sizeof(T)) return std::nullopt;
    T value;
    std::memcpy(&value, bytes.data() + at, sizeof value);
    return value;
}

// To open it for changes is enough.
DWORD Settle(const std::filesystem::path& file) {
    VIRTUAL_STORAGE_TYPE type{VIRTUAL_STORAGE_TYPE_DEVICE_VHDX, VIRTUAL_STORAGE_TYPE_VENDOR_MICROSOFT};
    KernelHandle opened;
    return OpenVirtualDisk(&type, file.c_str(), VIRTUAL_DISK_ACCESS_METAOPS, OPEN_VIRTUAL_DISK_FLAG_NONE, nullptr, opened.put());
}

}  // namespace

Result<Shared> VirtualDisk::Open(const std::filesystem::path& file) {
    auto disk = std::make_shared<VirtualDisk>();
    const auto open = [&]() -> Result<> {
        auto source = ReadableFile::Open(file);
        if (!source) return Fail(source.error());
        disk->m_file = std::move(*source);
        return {};
    };
    if (auto opened = open(); !opened) return Fail(opened.error());
    if (!disk->Settled()) {
        disk->m_file.reset();
        if (const DWORD error = Settle(file)) return Fail(ErrorText(file.wstring(), error));
        if (auto opened = open(); !opened) return Fail(opened.error());
    }
    if (!disk->Settled() || !disk->ReadTables()) return Fail(ErrorText(file.wstring(), ERROR_VHD_FORMAT_UNKNOWN));
    return disk;
}

// Whether the log is empty.
bool VirtualDisk::Settled() const {
    std::optional<Header> newest;
    for (const std::uint64_t at : kHeaders) {
        std::vector<std::uint8_t> bytes(sizeof(Header));
        if (!m_file->Read(at, bytes)) return false;
        const Header header = *At<Header>(bytes, 0);
        if (std::memcmp(header.sign, "head", 4) == 0 && (!newest || header.sequence > newest->sequence)) newest = header;
    }
    return newest && newest->log == GUID{};
}

bool VirtualDisk::ReadTables() {
    std::vector<std::uint8_t> regions(kRegionBytes);
    if (!m_file->Read(kRegions, regions) || std::memcmp(regions.data(), "regi", 4) != 0) return false;
    std::optional<Region> blocks, metadata;
    const std::uint32_t regionCount = std::min(*At<std::uint32_t>(regions, 8), 2047u);
    for (std::uint32_t i = 0; i < regionCount; ++i) {
        const Region region = *At<Region>(regions, 16 + i * sizeof(Region));
        if (region.id == kBlockTable) blocks = region;
        if (region.id == kMetadata) metadata = region;
    }
    if (!blocks || !metadata) return false;

    std::vector<std::uint8_t> items(std::min(metadata->size, 0x20000u));
    if (!m_file->Read(metadata->at, items) || std::memcmp(items.data(), "metadata", 8) != 0) return false;
    std::uint32_t flags = 0, sector = 0;
    const std::uint16_t itemCount = *At<std::uint16_t>(items, 10);
    for (std::uint32_t i = 0; i < itemCount; ++i) {
        const auto item = At<Item>(items, 32 + i * sizeof(Item));
        if (!item) return false;
        if (item->id == kFileParameters) {
            m_block = At<std::uint32_t>(items, item->at).value_or(0);
            flags = At<std::uint32_t>(items, item->at + 4ull).value_or(kHasParent);
        }
        if (item->id == kDiskSize) m_size = At<std::uint64_t>(items, item->at).value_or(0);
        if (item->id == kSectorSize) sector = At<std::uint32_t>(items, item->at).value_or(0);
    }
    // A disk that holds only the changes of another one is none of ours.
    if (m_block < (1u << 20) || m_block & (m_block - 1) || !m_size || (sector != 512 && sector != kPage) || flags & kHasParent) return false;

    // After as many blocks as one sector bitmap describes, there is an entry for that bitmap.
    const std::uint64_t together = (std::uint64_t{sector} << 23) / m_block, count = (m_size + m_block - 1) / m_block;
    std::vector<std::uint8_t> table((count + (count - 1) / together) * sizeof(std::uint64_t));
    if (table.size() > blocks->size || !m_file->Read(blocks->at, table)) return false;
    m_blocks.resize(count);
    for (std::uint64_t i = 0; i < count; ++i) {
        const std::uint64_t entry = *At<std::uint64_t>(table, (i + i / together) * sizeof(std::uint64_t));
        if ((entry & kStateMask) == kPresent) m_blocks[i] = entry & kPlaceMask;
    }
    return true;
}

bool VirtualDisk::Read(std::uint64_t at, std::span<std::uint8_t> to) const {
    if (at > m_size || m_size - at < to.size()) return false;
    while (!to.empty()) {
        const std::uint64_t place = m_blocks[at / m_block], skip = at % m_block;
        const auto part = to.first(static_cast<std::size_t>(std::min<std::uint64_t>(to.size(), m_block - skip)));
        if (!place) std::ranges::fill(part, std::uint8_t{0});
        else if (!m_file->Read(place + skip, part)) return false;
        at += part.size();
        to = to.subspan(part.size());
    }
    return true;
}

}  // namespace WM::Image
