// WSmacOS © 2026 Marek Wesołowski - wesmar
// Anything that can be read from any place on: a file, the disk in a file, a file on that disk.
#pragma once
#include "support/Common.h"
#include "support/Handle.h"
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <vector>

namespace WM::Image {

class Readable {
public:
    virtual ~Readable() = default;
    [[nodiscard]] virtual std::uint64_t size() const noexcept = 0;
    // All of it, or false.
    [[nodiscard]] virtual bool Read(std::uint64_t at, std::span<std::uint8_t> to) const = 0;
};
using Shared = std::shared_ptr<const Readable>;

class ReadableFile final : public Readable {
public:
    static Result<Shared> Open(const std::filesystem::path& file);
    [[nodiscard]] std::uint64_t size() const noexcept override { return m_size; }
    [[nodiscard]] bool Read(std::uint64_t at, std::span<std::uint8_t> to) const override;

private:
    FileHandle m_file;
    std::uint64_t m_size = 0;
};

// What lies in pieces in another one, one after the other.
struct Piece {
    static constexpr std::uint64_t kNowhere = ~0ull;  // zeros
    std::uint64_t at, size;
};
class ReadablePieces final : public Readable {
public:
    ReadablePieces(Shared from, std::vector<Piece> pieces);
    [[nodiscard]] std::uint64_t size() const noexcept override { return m_size; }
    [[nodiscard]] bool Read(std::uint64_t at, std::span<std::uint8_t> to) const override;

private:
    Shared m_from;
    std::vector<Piece> m_pieces;
    std::uint64_t m_size = 0;
};

}  // namespace WM::Image
