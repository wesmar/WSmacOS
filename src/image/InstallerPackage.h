// WSmacOS © 2026 Marek Wesołowski - wesmar
// Apple's InstallAssistant.pkg: a xar archive with the installer application (Payload: pbzx, that is
// xz blocks around a cpio archive) and, stored as it is, the 18 GB image the application installs from.
// The application wants the whole package as its Contents/SharedSupport/SharedSupport.dmg, with the
// signature in front of the image: Apple's own postinstall script links the package there.
#pragma once
#include "support/Common.h"
#include "support/Handle.h"
#include <cstdint>
#include <filesystem>
#include <span>
#include <vector>

namespace WM::Image {

struct ByteRange {
    std::uint64_t offset = 0, length = 0;
};

class InstallerPackage {
public:
    static Result<InstallerPackage> Open(const std::filesystem::path& file);

    // The application, without the image, as an uncompressed tar archive that keeps modes and links.
    Result<std::vector<std::uint8_t>> ApplicationTar(const ProgressFn& progress) const;
    // The size of the package, and so of SharedSupport.dmg.
    [[nodiscard]] std::uint64_t size() const noexcept { return m_size; }

private:
    Result<std::vector<std::uint8_t>> Read(ByteRange range) const;

    FileHandle m_file;
    std::uint64_t m_size = 0;
    ByteRange m_payload;
};

// Appends one file to a tar archive that has not been finished yet, and finishes it.
void AddTarFile(std::vector<std::uint8_t>& tar, std::string_view name, unsigned mode, std::span<const std::uint8_t> data);
void FinishTar(std::vector<std::uint8_t>& tar);

}  // namespace WM::Image
