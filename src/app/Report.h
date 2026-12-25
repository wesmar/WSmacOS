// WSmacOS © 2026 Marek Wesołowski - wesmar
// Everything needed to find a fault on a computer that is not at hand, in one ZIP file. Nothing is sent: the person sees
// what is in it and gives it to whom they like. Names of the person and the computer, and addresses, are taken out.
#pragma once
#include "support/Common.h"
#include <filesystem>

namespace WM::Cli {

// Into a folder, or as the file when `place` ends with ".zip"; the full name of the file.
Result<std::filesystem::path> WriteReport(const std::filesystem::path& place);

// The desktop of the user.
[[nodiscard]] std::filesystem::path ReportFolder();

}  // namespace WM::Cli
