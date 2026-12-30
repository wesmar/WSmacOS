// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "image/Pixels.h"
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>

#pragma comment(lib, "windowscodecs.lib")

namespace WM::Image {
namespace {

using Microsoft::WRL::ComPtr;

constexpr std::uint32_t kMostSide = 8192;
constexpr std::uint32_t kEdge = 128;  // what covers half of a pixel belongs to the icon, a shadow does not
constexpr int kMargin = 32;           // one part of so many stays free at each side

std::optional<Picture> PixelsOf(IWICBitmapSource& source) {
    ComPtr<IWICBitmapSource> weighted;
    UINT width = 0, height = 0;
    if (FAILED(WICConvertBitmapSource(GUID_WICPixelFormat32bppPBGRA, &source, &weighted)) || FAILED(weighted->GetSize(&width, &height)) || !width || !height ||
        width > kMostSide || height > kMostSide)
        return std::nullopt;
    Picture picture{width, height, std::vector<std::uint32_t>(std::size_t{width} * height)};
    const UINT row = width * 4;
    if (FAILED(weighted->CopyPixels(nullptr, row, row * height, reinterpret_cast<BYTE*>(picture.pixels.data())))) return std::nullopt;
    return picture;
}

}  // namespace

std::optional<Picture> Decode(IWICImagingFactory& wic, std::span<const std::uint8_t> file) {
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    if (file.empty() || FAILED(wic.CreateStream(&stream)) ||
        FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(file.data()), static_cast<DWORD>(file.size()))) ||
        FAILED(wic.CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) || FAILED(decoder->GetFrame(0, &frame)))
        return std::nullopt;
    return PixelsOf(*frame.Get());
}

Picture Trimmed(const Picture& whole) {
    const int wide = static_cast<int>(whole.width), high = static_cast<int>(whole.height);
    int left = wide, top = high, right = -1, bottom = -1;
    for (int y = 0; y < high; ++y)
        for (int x = 0; x < wide; ++x)
            if (whole.pixels[static_cast<std::size_t>(y) * whole.width + x] >> 24 >= kEdge) {
                left = std::min(left, x);
                right = std::max(right, x);
                top = std::min(top, y);
                bottom = y;
            }
    if (right < 0) return whole;
    const int filled = std::max(right - left, bottom - top) + 1, side = std::min(std::max(wide, high), filled + 2 * (filled / kMargin));
    const int fromX = (left + right + 1 - side) / 2, fromY = (top + bottom + 1 - side) / 2;
    Picture trimmed{static_cast<std::uint32_t>(side), static_cast<std::uint32_t>(side), std::vector<std::uint32_t>(static_cast<std::size_t>(side) * side)};
    // What is left of the shadow ends softly, not with the line where the picture is cut.
    const int margin = std::max(1, filled / kMargin);
    const auto faded = [&](std::uint32_t pixel, int beside) {
        const auto left256 = static_cast<std::uint32_t>(std::max(0, 256 - 256 * beside / margin));
        return ((pixel & 0x00FF00FF) * left256 >> 8 & 0x00FF00FF) | ((pixel >> 8 & 0x00FF00FF) * left256 & 0xFF00FF00);
    };
    for (int y = 0; y < side; ++y)
        for (int x = 0; x < side; ++x)
            if (const int inX = fromX + x, inY = fromY + y; inX >= 0 && inY >= 0 && inX < wide && inY < high) {
                const std::uint32_t pixel = whole.pixels[static_cast<std::size_t>(inY) * whole.width + inX];
                const int beside = std::max({0, left - inX, inX - right, top - inY, inY - bottom});
                trimmed.pixels[static_cast<std::size_t>(y) * side + x] = beside ? faded(pixel, beside) : pixel;
            }
    return trimmed;
}

HRESULT SourceOf(IWICImagingFactory& wic, const Picture& picture, IWICBitmapSource** source) {
    ComPtr<IWICBitmap> bitmap;
    const HRESULT made = wic.CreateBitmapFromMemory(
        picture.width, picture.height, GUID_WICPixelFormat32bppPBGRA, picture.width * 4, static_cast<UINT>(picture.pixels.size() * 4),
        reinterpret_cast<BYTE*>(const_cast<std::uint32_t*>(picture.pixels.data())), &bitmap);
    return SUCCEEDED(made) ? bitmap.CopyTo(source) : made;
}

std::optional<Picture> Scaled(IWICImagingFactory& wic, const Picture& picture, std::uint32_t side) {
    const std::uint32_t longer = std::max(picture.width, picture.height);
    if (longer == side) return picture;
    const auto fit = [&](std::uint32_t one) { return std::max(1u, static_cast<std::uint32_t>((std::uint64_t{one} * side + longer / 2) / longer)); };
    ComPtr<IWICBitmapSource> source;
    ComPtr<IWICBitmapScaler> scaler;
    if (FAILED(SourceOf(wic, picture, &source)) || FAILED(wic.CreateBitmapScaler(&scaler)) ||
        FAILED(scaler->Initialize(source.Get(), fit(picture.width), fit(picture.height), WICBitmapInterpolationModeHighQualityCubic)))
        return std::nullopt;
    return PixelsOf(*scaler.Get());
}

}  // namespace WM::Image
