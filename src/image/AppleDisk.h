// WSmacOS © 2026 Marek Wesołowski - wesmar
// The disk of an installed macOS as Windows can read it: the volumes of its APFS container and the files on them.
// For the small volume that holds what a Mac starts from. It neither writes, nor opens encrypted files, nor reads the
// sealed system volume, whose tree is built in another way.
#pragma once
#include "image/Readable.h"
#include <array>
#include <optional>
#include <string>
#include <string_view>

namespace WM::Image {

class AppleDisk {
public:
    enum class Role : std::uint16_t { kNone = 0, kSystem = 1, kRecovery = 4, kMemory = 8, kStart = 0x10, kData = 0x40, kUpdate = 0xC0 };
    struct Volume {
        std::string name, id, group;  // `group`: joins the system with the data of its user; as macOS writes such numbers
        Role role = Role::kNone;
        std::uint64_t tree = 0, map = 0;  // where its files are
        bool hashed = false;              // names come with a number in front
        bool encrypted = false;
    };
    struct Entry {
        std::string name;
        std::uint64_t id = 0;
        bool folder = false, link = false;
    };

    // `name`: for the message, when it is not such a disk.
    static Result<AppleDisk> Open(Shared disk, std::wstring_view name);
    AppleDisk(AppleDisk&&) noexcept;
    AppleDisk& operator=(AppleDisk&&) noexcept;
    ~AppleDisk();

    [[nodiscard]] const std::vector<Volume>& volumes() const noexcept { return m_volumes; }
    [[nodiscard]] const Volume* Find(Role role) const;
    // The number of the disk itself, as its partition table has it.
    [[nodiscard]] const std::array<std::uint8_t, 16>& id() const noexcept;

    // Paths begin at the top of the volume: "a/b". Nothing: there is no such file or folder, or it cannot be read.
    [[nodiscard]] std::optional<std::vector<Entry>> List(const Volume& volume, std::string_view folder) const;
    [[nodiscard]] std::optional<std::vector<std::uint8_t>> Read(const Volume& volume, std::string_view file) const;
    // Where on the disk the file is.
    [[nodiscard]] std::optional<std::vector<Piece>> Find(const Volume& volume, std::string_view file) const;

private:
    class Container;
    explicit AppleDisk(std::unique_ptr<Container> container);

    std::unique_ptr<Container> m_container;
    std::vector<Volume> m_volumes;
};

}  // namespace WM::Image
