// WSmacOS © 2026 Marek Wesołowski - wesmar
// Where macOS comes from: always Apple's own servers. The installer is in the public catalog of
// software updates, the small system it starts from is what a Mac loads for its Internet Recovery.
#pragma once
#include "net/Http.h"
#include <cstdint>
#include <string>
#include <vector>

namespace WM::Image {

struct Source {
    Net::Request file, checksums;
    std::uint64_t bytes = 0;       // 0: the server did not say
    std::wstring version, build;   // of the installer
};

// The newest full installer of this major version that still runs on Intel processors.
Result<Source> FindInstaller(std::uint32_t major, std::stop_token stop);
// The newest Recovery for the Mac that the virtual machine says it is.
Result<Source> FindRecovery(std::stop_token stop);

// Loads a source with its list of checksums, which stays beside the file ("....chunklist"). The list
// came over HTTPS or carries the signature of Apple.
Result<> Load(const Source& source, const std::filesystem::path& file, const ProgressFn& progress, const LogFn& log, std::stop_token stop);

}  // namespace WM::Image
