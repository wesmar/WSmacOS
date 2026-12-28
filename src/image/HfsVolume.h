// WSmacOS © 2026 Marek Wesołowski - wesmar
// A volume of the kind that macOS had before APFS. The Recovery that Apple's servers give out still is one.
#pragma once
#include "image/Readable.h"
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace WM::Image {

class HfsVolume {
public:
    // `at`: where it begins on the disk.
    static std::optional<HfsVolume> Open(Shared disk, std::uint64_t at);

    // As macOS calls it: "B3E20F39-...".
    [[nodiscard]] const std::string& id() const noexcept { return m_id; }
    struct Name {
        std::string name;
        bool folder;
    };
    // What is in a folder; "" is the top one.
    [[nodiscard]] std::vector<Name> List(std::string_view folder) const;
    // Where on the disk the file is.
    [[nodiscard]] std::optional<std::vector<Piece>> Find(std::string_view file) const;
    // "a/b", exactly as it is written there. Nothing: there is no such file, or it lies in too many pieces.
    [[nodiscard]] std::optional<std::vector<std::uint8_t>> Read(std::string_view file) const;

private:
    struct Entry { bool folder; std::uint32_t id; std::vector<Piece> pieces; };
    HfsVolume() = default;
    [[nodiscard]] const Entry* Walk(std::string_view path) const;

    Shared m_disk;
    std::string m_id;
    std::map<std::pair<std::uint32_t, std::string>, Entry> m_entries;  // by the folder and the name
};

}  // namespace WM::Image
