// WSmacOS © 2026 Marek Wesołowski - wesmar
// The icon of an application of macOS as Windows wants it.
#pragma once
#include <filesystem>

namespace WM::Apps {

constexpr unsigned kIconPixels = 320;  // of a picture from macOS, each way: list.js has the same number

// Whether macOS has drawn this picture as large as that, or it is still one of an older version.
bool IsLarge(const std::filesystem::path& png);

// An icon file with all sizes that Windows shows, each made from the picture itself. macOS leaves a wide margin around its icons,
// Windows does not: beside others they would look small, so it goes.
bool WriteIcon(const std::filesystem::path& png, const std::filesystem::path& icon);

}  // namespace WM::Apps
