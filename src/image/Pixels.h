// WSmacOS © 2026 Marek Wesołowski - wesmar
// Pictures in memory, and what is done to an icon of macOS before Windows shows it.
#pragma once
#include <Windows.h>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

struct IWICImagingFactory;
struct IWICBitmapSource;

namespace WM::Image {

struct Picture {
    std::uint32_t width = 0, height = 0;
    std::vector<std::uint32_t> pixels;  // 0xAARRGGBB, weighted with their share, the first row first
};

// PNG, JPEG and whatever else Windows knows.
std::optional<Picture> Decode(IWICImagingFactory& wic, std::span<const std::uint8_t> file);
// macOS leaves a wide margin around its icons, Windows does not: beside others they would look small. This is the square that the
// icon itself fills, with a narrow one.
Picture Trimmed(const Picture& whole);
// Another size, both sides alike: as large as fits into a square with this side.
std::optional<Picture> Scaled(IWICImagingFactory& wic, const Picture& picture, std::uint32_t side);
HRESULT SourceOf(IWICImagingFactory& wic, const Picture& picture, IWICBitmapSource** source);

}  // namespace WM::Image
