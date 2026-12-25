// WSmacOS © 2026 Marek Wesołowski - wesmar
// The disk inside an image of Apple's (.dmg), packed or not.
#pragma once
#include "image/Readable.h"
#include <map>
#include <string>

namespace WM::Image {

class DiskImage final : public Readable {
public:
    static Result<std::shared_ptr<const DiskImage>> Open(Shared file, std::wstring_view name);
    [[nodiscard]] std::uint64_t size() const noexcept override { return m_size; }
    [[nodiscard]] bool Read(std::uint64_t at, std::span<std::uint8_t> to) const override;
    // Where its partitions begin.
    [[nodiscard]] const std::vector<std::uint64_t>& partitions() const noexcept { return m_partitions; }

private:
    struct Chunk { std::uint64_t at, size, offset, length; std::uint32_t kind; };
    [[nodiscard]] bool ReadTables();
    [[nodiscard]] const std::vector<std::uint8_t>* Unpacked(const Chunk& chunk) const;

    Shared m_file;
    std::uint64_t m_size = 0;
    std::vector<std::uint64_t> m_partitions;
    std::vector<Chunk> m_chunks;
    mutable std::map<std::uint64_t, std::vector<std::uint8_t>> m_unpacked;
};

}  // namespace WM::Image
