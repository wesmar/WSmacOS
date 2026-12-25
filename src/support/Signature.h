// WSmacOS © 2026 Marek Wesołowski - wesmar
// Who signed a file. Nothing here goes to the network.
#pragma once
#include <Windows.h>
#include <filesystem>

namespace WM::Signature {

// This program carries a valid signature; one that somebody built from the sources has none.
[[nodiscard]] bool Signed();
// `file`, opened as `handle`, is unchanged since the publisher of this very program signed it.
[[nodiscard]] bool FromOurPublisher(const std::filesystem::path& file, HANDLE handle);

}  // namespace WM::Signature
