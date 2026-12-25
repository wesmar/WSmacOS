// WSmacOS © 2026 Marek Wesołowski - wesmar
// What a Mac can start: a kernel and what it has to know. Found where Apple's boot loader would look: on the disk of a
// macOS that is off, or in the Recovery that Apple's servers give out. Nothing is written there.
#pragma once
#include "image/AppleDisk.h"
#include "support/Common.h"
#include <array>
#include <filesystem>
#include <string>

namespace WM::Setup {

struct Bootable {
    std::vector<std::uint8_t> kernel;              // the collection with Apple's kexts
    std::vector<std::uint8_t> rootHash, manifest;  // the seal of the system
    std::string volume;                            // the number of the one to start from
    bool group = true;                             // or of the group whose system is to be started
    std::string snapshot;                          // of the sealed system there
    std::string arguments;                         // for the kernel
    bool base = false;                             // Recovery or an installer, which may change what macOS protects
    std::string version;                           // for people: "26.7.5 (25G450)"; empty during an installation

    // The disk with that volume is a file, and macOS gets it in memory.
    std::filesystem::path image;       // a file of Windows, or
    std::vector<Image::Piece> pieces;  // one on the disk of macOS,
    std::array<std::uint8_t, 16> disk{};  // which has this number
    std::uint64_t imageBytes = 0;
};

// `wanted`: the NVRAM value by which macOS says what to start. Empty, or nothing that is there: the first macOS on the disk.
Result<Bootable> FindSystem(const std::filesystem::path& disk, std::span<const std::uint8_t> wanted);
// The Recovery that belongs to it.
Result<Bootable> FindRecovery(const std::filesystem::path& disk, std::span<const std::uint8_t> wanted);
// BaseSystem.dmg from Apple's servers, checked.
Result<Bootable> OpenRecovery(const std::filesystem::path& image);

}  // namespace WM::Setup
