// WSmacOS © 2026 Marek Wesołowski - wesmar
// The archive that every installer package of macOS is (.pkg): a table of contents in XML, and the files one after the other.
#pragma once
#include "image/Readable.h"
#include <optional>
#include <string>
#include <vector>

namespace WM::Image {

struct XarEntry {
    std::wstring name;                  // without its folder
    std::uint64_t offset = 0, length = 0;  // in the archive, as it is packed there
};

// The files that have contents. Nothing: this is no such archive.
std::optional<std::vector<XarEntry>> ReadXar(const Readable& file);

}  // namespace WM::Image
