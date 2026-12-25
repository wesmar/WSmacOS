// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "image/DiskImage.h"
#include <wincrypt.h>
#include <algorithm>
#include <bit>
#include <cstring>
#include <string_view>
extern "C" {
#include "puff.h"
}

namespace WM::Image {
namespace {

using Bytes = std::vector<std::uint8_t>;

constexpr std::uint64_t kSector = 512, kMostText = 64u << 20, kMostChunk = 64u << 20;
constexpr std::uint32_t kEmpty = 0, kPlain = 1, kIgnored = 2, kZlib = 0x80000005, kRemark = 0x7FFFFFFE, kEnd = 0xFFFFFFFF;
constexpr std::size_t kTail = 512, kTableHead = 204, kTableEntry = 40;  // the last sector of the image; a table of chunks

template <class T>
T Big(const Bytes& bytes, std::size_t at) {  // the callers know that it is there
    T value;
    std::memcpy(&value, bytes.data() + at, sizeof value);
    return std::byteswap(value);
}

}  // namespace

Result<std::shared_ptr<const DiskImage>> DiskImage::Open(Shared file, std::wstring_view name) {
    auto image = std::make_shared<DiskImage>();
    image->m_file = std::move(file);
    if (!image->ReadTables()) return Fail(ErrorText(name, ERROR_INVALID_DATA));
    return image;
}

bool DiskImage::ReadTables() {
    Bytes tail(kTail);
    if (m_file->size() < kTail || !m_file->Read(m_file->size() - kTail, tail) || std::memcmp(tail.data(), "koly", 4) != 0 || Big<std::uint64_t>(tail, 24)) return false;
    const auto length = Big<std::uint64_t>(tail, 224);
    if (length > kMostText) return false;
    std::string text(static_cast<std::size_t>(length), '\0');  // a property list; the tables stand there in Base64
    if (!m_file->Read(Big<std::uint64_t>(tail, 216), {reinterpret_cast<std::uint8_t*>(text.data()), text.size()})) return false;

    constexpr std::string_view kOpen = "<data>", kClose = "</data>";
    for (std::size_t at = 0; (at = text.find(kOpen, at)) != text.npos;) {
        const std::size_t begin = at + kOpen.size(), end = text.find(kClose, begin);
        if (end == text.npos) return false;
        at = end;
        DWORD size = 0;
        const auto decode = [&](BYTE* to) { return CryptStringToBinaryA(text.data() + begin, static_cast<DWORD>(end - begin), CRYPT_STRING_BASE64, to, &size, nullptr, nullptr); };
        if (!decode(nullptr)) continue;
        Bytes table(size);
        if (!decode(table.data()) || size < kTableHead || std::memcmp(table.data(), "mish", 4) != 0) continue;
        const auto first = Big<std::uint64_t>(table, 8);
        const std::size_t count = Big<std::uint32_t>(table, 200);
        if (Big<std::uint64_t>(table, 24) || count > (size - kTableHead) / kTableEntry) return false;  // it would count from another place
        m_partitions.push_back(first * kSector);
        for (std::size_t i = 0; i < count; ++i) {
            const std::size_t entry = kTableHead + i * kTableEntry;
            const Chunk chunk{(first + Big<std::uint64_t>(table, entry + 8)) * kSector, Big<std::uint64_t>(table, entry + 16) * kSector, Big<std::uint64_t>(table, entry + 24), Big<std::uint64_t>(table, entry + 32), Big<std::uint32_t>(table, entry)};
            if (chunk.kind != kEnd && chunk.kind != kRemark && chunk.size) m_chunks.push_back(chunk);
        }
    }
    std::ranges::sort(m_chunks, {}, &Chunk::at);
    for (const Chunk& chunk : m_chunks) m_size = std::max(m_size, chunk.at + chunk.size);
    return !m_chunks.empty();
}

const Bytes* DiskImage::Unpacked(const Chunk& chunk) const {
    const auto [place, fresh] = m_unpacked.try_emplace(chunk.at);
    Bytes& whole = place->second;
    if (!fresh) return whole.empty() ? nullptr : &whole;
    if (chunk.kind != kZlib || chunk.length < 2 || chunk.length > kMostChunk || chunk.size > kMostChunk) return nullptr;
    Bytes packed(static_cast<std::size_t>(chunk.length));
    if (!m_file->Read(chunk.offset, packed)) return nullptr;
    whole.resize(static_cast<std::size_t>(chunk.size));
    unsigned long size = static_cast<unsigned long>(whole.size()), source = static_cast<unsigned long>(packed.size() - 2);
    if (puff(whole.data(), &size, packed.data() + 2, &source) == 0 && size == whole.size()) return &whole;  // behind the zlib header
    whole.clear();
    return nullptr;
}

bool DiskImage::Read(std::uint64_t at, std::span<std::uint8_t> to) const {
    while (!to.empty()) {
        const auto next = std::ranges::upper_bound(m_chunks, at, {}, &Chunk::at);
        if (next == m_chunks.begin()) return false;
        const Chunk& chunk = *(next - 1);
        const std::uint64_t skip = at - chunk.at;
        if (skip >= chunk.size) return false;
        const auto part = to.first(static_cast<std::size_t>(std::min<std::uint64_t>(to.size(), chunk.size - skip)));
        if (chunk.kind == kEmpty || chunk.kind == kIgnored) std::ranges::fill(part, std::uint8_t{0});
        else if (chunk.kind == kPlain) {
            if (!m_file->Read(chunk.offset + skip, part)) return false;
        } else {
            const Bytes* const whole = Unpacked(chunk);
            if (!whole) return false;
            std::copy_n(whole->begin() + static_cast<std::ptrdiff_t>(skip), part.size(), part.begin());
        }
        at += part.size();
        to = to.subspan(part.size());
    }
    return true;
}

}  // namespace WM::Image
