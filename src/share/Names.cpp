// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "share/Names.h"
#include "share/Fuse.h"
#include "support/Common.h"
#include <algorithm>

namespace WM::Share {
namespace {

constexpr wchar_t kPrivate = 0xF000;

constexpr bool Forbidden(wchar_t c) { return c < 0x20 || std::wstring_view(L"\"*:<>?\\|").contains(c); }

}  // namespace

std::optional<std::wstring> ToWindows(std::string_view name) {
    if (name.empty() || name == "." || name == ".." || name.find_first_of(std::string_view("/\0", 2)) != name.npos) return std::nullopt;
    const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, name.data(), static_cast<int>(name.size()), nullptr, 0);
    if (length <= 0) return std::nullopt;
    std::wstring text(static_cast<std::size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, name.data(), static_cast<int>(name.size()), text.data(), length);
    for (wchar_t& c : text)
        if (Forbidden(c)) c |= kPrivate;
    if (text.back() == L' ' || text.back() == L'.') text.back() |= kPrivate;
    return text;
}

std::string ToGuest(std::wstring_view name) {
    std::wstring text(name);
    for (std::size_t i = 0; i < text.size(); ++i) {
        const wchar_t plain = text[i] & 0xFFF;
        const bool last = i + 1 == text.size();
        if ((text[i] & 0xFF80) == kPrivate && plain && (Forbidden(plain) || (last && (plain == L' ' || plain == L'.')))) text[i] = plain;
    }
    return ToUtf8(text);
}

std::wstring Compose(std::wstring_view name) {
    std::wstring text(name);
    if (std::ranges::all_of(name, [](wchar_t c) { return c < 0x80; })) return text;
    const int length = NormalizeString(NormalizationC, name.data(), static_cast<int>(name.size()), nullptr, 0);
    if (length <= 0) return text;
    std::wstring whole(static_cast<std::size_t>(length), L'\0');
    const int made = NormalizeString(NormalizationC, name.data(), static_cast<int>(name.size()), whole.data(), length);
    if (made <= 0) return text;
    whole.resize(static_cast<std::size_t>(made));
    return whole;
}

int ToGuestError(DWORD error) {
    switch (error) {
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
    case ERROR_INVALID_NAME:
    case ERROR_BAD_PATHNAME:
    case ERROR_DELETE_PENDING:
    case ERROR_BAD_NETPATH:
    case ERROR_BAD_NET_NAME:
    case ERROR_NOT_READY: return Fuse::kNoEntry;
    case ERROR_ACCESS_DENIED: case ERROR_PRIVILEGE_NOT_HELD: case ERROR_CANT_ACCESS_FILE: return Fuse::kAccess;
    case ERROR_SHARING_VIOLATION: case ERROR_LOCK_VIOLATION: case ERROR_USER_MAPPED_FILE: case ERROR_BUSY: return Fuse::kBusy;
    case ERROR_FILE_EXISTS: case ERROR_ALREADY_EXISTS: return Fuse::kExists;
    case ERROR_NOT_SAME_DEVICE: return Fuse::kOtherDevice;
    case ERROR_DIRECTORY: return Fuse::kNotDirectory;
    case ERROR_DIR_NOT_EMPTY: return Fuse::kNotEmpty;
    case ERROR_DISK_FULL: case ERROR_HANDLE_DISK_FULL: case ERROR_DISK_QUOTA_EXCEEDED: return Fuse::kNoSpace;
    case ERROR_WRITE_PROTECT: return Fuse::kReadOnly;
    case ERROR_TOO_MANY_LINKS: return Fuse::kManyLinks;
    case ERROR_FILENAME_EXCED_RANGE: case ERROR_BUFFER_OVERFLOW: return Fuse::kNameTooLong;
    case ERROR_FILE_TOO_LARGE: return Fuse::kTooBig;
    case ERROR_NOT_ENOUGH_MEMORY: case ERROR_OUTOFMEMORY: case ERROR_NO_SYSTEM_RESOURCES: return Fuse::kNoMemory;
    case ERROR_TOO_MANY_OPEN_FILES: return Fuse::kTooManyFiles;
    case ERROR_INVALID_PARAMETER: case ERROR_NEGATIVE_SEEK: return Fuse::kInvalid;
    case ERROR_INVALID_FUNCTION: case ERROR_NOT_SUPPORTED: case ERROR_EAS_NOT_SUPPORTED: return Fuse::kNotSupported;
    case ERROR_INVALID_HANDLE: return Fuse::kBadFile;
    default: return Fuse::kInputOutput;
    }
}

}  // namespace WM::Share
