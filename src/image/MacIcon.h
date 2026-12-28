// WSmacOS © 2026 Marek Wesołowski - wesmar
// The picture that a file of macOS shows for itself: the icon of the application inside a disk image or an installer package,
// an icon file, or the preview that Pages, Numbers and Keynote put into their documents.
#pragma once
#include "image/Pixels.h"
#include "image/Readable.h"
#include <optional>

namespace WM::Image {

// At most `size` pixels each way. Nothing: the file holds none, or is not of these kinds.
std::optional<Picture> PictureOf(const Shared& file, std::uint32_t size, IWICImagingFactory& wic);

}  // namespace WM::Image
