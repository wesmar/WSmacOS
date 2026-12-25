// WSmacOS © 2026 Marek Wesołowski - wesmar
// File names between macOS and Windows.
//
// What Windows does not allow in a name (: * ? " < > | \, control characters, a space or a period at
// the end) is kept in the private range of Unicode at U+F000, as WSL does it: both show the right name.
#pragma once
#include <Windows.h>
#include <optional>
#include <string>
#include <string_view>

namespace WM::Share {

// One name, never a path: nullopt for ".", "..", one with a slash and text that is not UTF-8.
[[nodiscard]] std::optional<std::wstring> ToWindows(std::string_view name);
[[nodiscard]] std::string ToGuest(std::wstring_view name);
// With letters and their accents in one character. macOS often takes them apart (a letter, then its accent), files made on Windows have them whole.
[[nodiscard]] std::wstring Compose(std::wstring_view name);

// The number of Linux for an error of Windows.
[[nodiscard]] int ToGuestError(DWORD error);

}  // namespace WM::Share
