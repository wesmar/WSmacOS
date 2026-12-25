// WSmacOS © 2026 Marek Wesołowski - wesmar
// The inside of a VHDX, read without mounting it: Windows sees no new disk, needs no letter for it and changes
// nothing. Only for a disk that no machine uses, because its blocks move while one writes. The one exception: after a
// power cut the last changes are still in the log of the file, and Windows is asked first to put them in their places.
#pragma once
#include "image/Readable.h"

namespace WM::Image {

class VirtualDisk final : public Readable {
public:
    static Result<Shared> Open(const std::filesystem::path& file);
    [[nodiscard]] std::uint64_t size() const noexcept override { return m_size; }
    // Places that were never written are zero.
    [[nodiscard]] bool Read(std::uint64_t at, std::span<std::uint8_t> to) const override;

private:
    [[nodiscard]] bool Settled() const;
    [[nodiscard]] bool ReadTables();

    Shared m_file;
    std::uint64_t m_size = 0;
    std::uint32_t m_block = 0;
    std::vector<std::uint64_t> m_blocks;  // where each one is in the file; 0: nowhere
};

}  // namespace WM::Image
