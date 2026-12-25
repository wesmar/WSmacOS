// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "image/Readable.h"
#include <algorithm>

namespace WM::Image {

Result<Shared> ReadableFile::Open(const std::filesystem::path& file) {
    auto source = std::make_shared<ReadableFile>();
    source->m_file.reset(CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    LARGE_INTEGER size{};
    if (!source->m_file || !GetFileSizeEx(source->m_file.get(), &size)) return Fail(ErrorText(file.wstring(), GetLastError()));
    source->m_size = static_cast<std::uint64_t>(size.QuadPart);
    return source;
}

bool ReadableFile::Read(std::uint64_t at, std::span<std::uint8_t> to) const {
    while (!to.empty()) {
        OVERLAPPED place{};
        place.Offset = static_cast<DWORD>(at);
        place.OffsetHigh = static_cast<DWORD>(at >> 32);
        DWORD read = 0;
        const DWORD wanted = static_cast<DWORD>(std::min<std::size_t>(to.size(), 64u << 20));
        if (!ReadFile(m_file.get(), to.data(), wanted, &read, &place) || read != wanted) return false;
        at += read;
        to = to.subspan(read);
    }
    return true;
}

ReadablePieces::ReadablePieces(Shared from, std::vector<Piece> pieces) : m_from(std::move(from)), m_pieces(std::move(pieces)) {
    for (const Piece& piece : m_pieces) m_size += piece.size;
}

bool ReadablePieces::Read(std::uint64_t at, std::span<std::uint8_t> to) const {
    if (at > m_size || m_size - at < to.size()) return false;
    for (const Piece& piece : m_pieces) {
        if (to.empty()) break;
        if (at >= piece.size) {
            at -= piece.size;
            continue;
        }
        const auto part = to.first(static_cast<std::size_t>(std::min<std::uint64_t>(to.size(), piece.size - at)));
        if (piece.at == Piece::kNowhere) std::ranges::fill(part, std::uint8_t{0});
        else if (!m_from->Read(piece.at + at, part)) return false;
        to = to.subspan(part.size());
        at = 0;
    }
    return true;
}

}  // namespace WM::Image
