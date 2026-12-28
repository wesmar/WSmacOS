// WSmacOS © 2026 Marek Wesołowski - wesmar
// What the windows of macOS leave for the next time: where the person has put those of an application, and the edges that were
// weighed, so that the first window has its corners and its shadow at once.
#pragma once
#include "windows/Pictures.h"
#include <Windows.h>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>

namespace WM::Windows {

struct Place {
    LONG x = 0, y = 0;  // of the window while it is not maximized
    DWORD zoomed = 0;

    bool operator==(const Place&) const = default;
};

// In the settings of the person.
std::optional<Place> ReadPlace(const std::wstring& app);
void WritePlace(const std::wstring& app, const Place& place);

using Frames = std::map<std::pair<std::wstring, bool>, std::shared_ptr<const Frame>>;  // of a shape; and whether in front

// Nothing for a file that is not there or not whole.
Frames ReadFrames(const std::filesystem::path& file);
void WriteFrames(const std::filesystem::path& file, const Frames& frames);

}  // namespace WM::Windows
