// WSmacOS © 2026 Marek Wesołowski - wesmar
// Project-wide constants.
#pragma once
#include "resources/version.h"
#include <cstdint>

namespace WM::Config {

inline constexpr wchar_t kAppTitle[] = L"WSmacOS";
inline constexpr wchar_t kAppVersion[] = L"" WSMACOS_VERSION_TEXT;
inline constexpr wchar_t kCopyright[] = L"© 2026 Marek Wesołowski - wesmar";
inline constexpr wchar_t kSupportUrl[] = L"https://kvc.pl/wsmacos";
// The releases, and the file in each of them that names its version (build_msi.ps1).
inline constexpr wchar_t kReleases[] = L"https://github.com/wesmar/WSmacOS/releases/";
inline constexpr wchar_t kReleaseFile[] = L"WSmacOS.json";
inline constexpr wchar_t kRegKey[] = L"Software\\KVC\\WSmacOS";
// The Metal to Vulkan library, next to WSmacOS.exe unless --graphics names another one.
inline constexpr wchar_t kGraphicsLibrary[] = L"WSmacOS.dll";
// Host Device Virtualization with section backed ranges and the Ex initialization: Windows 10 2004.
inline constexpr std::uint32_t kMinWindowsBuild = 19041;
// The last macOS with drivers for Intel processors, and the names of its files from Apple in our folder.
inline constexpr std::uint32_t kSystemVersion = 26;
inline constexpr wchar_t kInstallerPackage[] = L"InstallAssistant.pkg";
inline constexpr wchar_t kRecoveryImage[] = L"BaseSystem.dmg";

}  // namespace WM::Config
