// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "image/RawDisk.h"
#include "support/Handle.h"
#include <objbase.h>
#include <algorithm>
#include <array>
#include <cstring>

namespace WM::Image {
namespace {

using Footer = std::array<std::uint8_t, 512>;

template <class T>
void Put(Footer& footer, std::size_t at, T value) {
    for (std::size_t i = sizeof(T); i--; value = static_cast<T>(static_cast<std::uint64_t>(value) >> 8)) footer[at + i] = static_cast<std::uint8_t>(value);
}

// The geometry the VHD specification computes for a size: cylinders, heads, sectors per track.
std::uint32_t Geometry(std::uint64_t bytes) {
    const std::uint64_t sectors = std::min<std::uint64_t>(bytes / 512, 65535ull * 16 * 255);
    std::uint64_t perTrack = 255, heads = 16, tracks = sectors / 255;
    if (sectors < 65535ull * 16 * 63) {
        perTrack = 17;
        tracks = sectors / perTrack;
        heads = std::max<std::uint64_t>(4, (tracks + 1023) / 1024);
        if (tracks >= heads * 1024 || heads > 16) {
            perTrack = 31;
            heads = 16;
            tracks = sectors / perTrack;
        }
        if (tracks >= heads * 1024) {
            perTrack = 63;
            heads = 16;
            tracks = sectors / perTrack;
        }
    }
    return static_cast<std::uint32_t>(tracks / heads << 16 | heads << 8 | perTrack);
}

Footer MakeFooter(std::uint64_t bytes) {
    Footer footer{};
    std::memcpy(footer.data(), "conectix", 8);
    Put<std::uint32_t>(footer, 8, 2);
    Put<std::uint32_t>(footer, 12, 0x0001'0000);
    Put<std::uint64_t>(footer, 16, ~0ull);  // fixed: no further header
    std::memcpy(footer.data() + 28, "wsmc", 4);
    Put<std::uint32_t>(footer, 32, 0x0001'0000);
    std::memcpy(footer.data() + 36, "Wi2k", 4);
    Put<std::uint64_t>(footer, 40, bytes);
    Put<std::uint64_t>(footer, 48, bytes);
    Put<std::uint32_t>(footer, 56, Geometry(bytes));
    Put<std::uint32_t>(footer, 60, 2);  // fixed
    GUID id{};
    (void)CoCreateGuid(&id);
    std::memcpy(footer.data() + 68, &id, sizeof id);
    std::uint32_t sum = 0;
    for (const std::uint8_t byte : footer) sum += byte;
    Put<std::uint32_t>(footer, 64, ~sum);
    return footer;
}

std::unexpected<std::wstring> Error(const std::filesystem::path& file) { return Fail(ErrorText(file.wstring(), GetLastError())); }

Result<> Append(HANDLE file, const std::filesystem::path& name) {
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size)) return Error(name);
    LARGE_INTEGER end = size;
    DWORD done = 0;
    if (size.QuadPart >= 512) {
        char cookie[8]{};
        LARGE_INTEGER last;
        last.QuadPart = size.QuadPart - 512;
        if (!SetFilePointerEx(file, last, nullptr, FILE_BEGIN) || !ReadFile(file, cookie, sizeof cookie, &done, nullptr)) return Error(name);
        if (std::memcmp(cookie, "conectix", sizeof cookie) == 0) return {};
    }
    constexpr LONGLONG kUnit = 1 << 20;
    end.QuadPart = (size.QuadPart + kUnit - 1) / kUnit * kUnit;
    const Footer footer = MakeFooter(static_cast<std::uint64_t>(end.QuadPart));
    if (!SetFilePointerEx(file, end, nullptr, FILE_BEGIN) || !WriteFile(file, footer.data(), static_cast<DWORD>(footer.size()), &done, nullptr))
        return Error(name);
    return {};
}

}  // namespace

Result<> MakeRawDisk(const std::filesystem::path& file) {
    const FileHandle handle(CreateFileW(file.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!handle) return Error(file);
    return Append(handle.get(), file);
}

Result<> WriteRawDisk(const std::filesystem::path& file, std::span<const std::uint8_t> data) {
    const FileHandle handle(CreateFileW(file.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!handle) return Error(file);
    DWORD done = 0;
    for (std::size_t at = 0; at < data.size(); at += done)
        if (!WriteFile(handle.get(), data.data() + at, static_cast<DWORD>(std::min<std::size_t>(data.size() - at, 64u << 20)), &done, nullptr))
            return Error(file);
    return Append(handle.get(), file);
}

}  // namespace WM::Image
