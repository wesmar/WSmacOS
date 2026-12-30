// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "share/WindowsFile.h"
#include "share/Names.h"
#include "support/Common.h"
#include <winioctl.h>
#include <winternl.h>
#include <algorithm>
#include <cstring>
#include <memory>

#pragma comment(lib, "ntdll.lib")

// ntifs.h
extern "C" NTSYSAPI NTSTATUS NTAPI NtQueryInformationByName(OBJECT_ATTRIBUTES*, IO_STATUS_BLOCK*, void*, ULONG, FILE_INFORMATION_CLASS);
extern "C" NTSYSAPI NTSTATUS NTAPI NtQueryInformationFile(HANDLE, IO_STATUS_BLOCK*, void*, ULONG, FILE_INFORMATION_CLASS);
extern "C" NTSYSAPI NTSTATUS NTAPI NtSetEaFile(HANDLE, IO_STATUS_BLOCK*, void*, ULONG);

namespace WM::Share {
namespace {

struct Stat {  // FILE_STAT_INFORMATION; from `lxFlags` on FILE_STAT_LX_INFORMATION
    LARGE_INTEGER id, created, accessed, written, changed, allocated, size;
    ULONG attributes, tag, links, access;
    ULONG lxFlags, user, group, mode, major, minor;
};
static_assert(sizeof(Stat) == 96);
constexpr auto kStat = static_cast<FILE_INFORMATION_CLASS>(68), kLxStat = static_cast<FILE_INFORMATION_CLASS>(70);
constexpr ULONG kStatSize = offsetof(Stat, lxFlags) , kHasMode = 4;

constexpr DWORD kLxLink = 0xA000001D;  // IO_REPARSE_TAG_LX_SYMLINK
constexpr char kModeName[] = "$LXMOD";
constexpr DWORD kRenameReadOnlyToo = 0x40;   // FILE_RENAME_IGNORE_READONLY_ATTRIBUTE of ntifs.h

struct Reparse {  // REPARSE_DATA_BUFFER
    ULONG tag;
    USHORT length, reserved;
    union {
        struct { USHORT nameAt, nameLength, printAt, printLength; ULONG flags; wchar_t text[1]; } symlink;
        struct { USHORT nameAt, nameLength, printAt, printLength; wchar_t text[1]; } junction;
        struct { ULONG version; char text[1]; } lx;
    };
};
constexpr std::size_t kReparseHeader = offsetof(Reparse, symlink);
constexpr DWORD kReparseRoom = MAXIMUM_REPARSE_DATA_BUFFER_SIZE;

FileFacts Facts(const Stat& stat, bool extended) {
    const auto number = [](LARGE_INTEGER value) { return static_cast<UINT64>(value.QuadPart); };
    FileFacts facts{
        .id = number(stat.id),
        .size = number(stat.size),
        .allocated = number(stat.allocated),
        .accessed = number(stat.accessed),
        .modified = number(stat.written),
        .changed = number(stat.changed),
        .attributes = stat.attributes,
        .tag = stat.attributes & FILE_ATTRIBUTE_REPARSE_POINT ? stat.tag : 0,
        .links = stat.links,
        .mode = {}};
    if (extended && stat.lxFlags & kHasMode) facts.mode = stat.mode;
    return facts;
}

bool Failed(NTSTATUS status) {
    if (status >= 0) return false;
    SetLastError(RtlNtStatusToDosError(status));
    return true;
}

// The class of information is newer than the file system or Windows.
bool Unknown(DWORD error) {
    return error == ERROR_INVALID_PARAMETER || error == ERROR_NOT_SUPPORTED || error == ERROR_INVALID_FUNCTION || error == ERROR_CALL_NOT_IMPLEMENTED;
}

// Tries once more to remove or to replace a file that is read-only: on a Mac the permission of its directory counts.
template <class T>
bool Unprotected(const std::wstring& path, const T& change) {
    const DWORD error = GetLastError();
    const DWORD attributes = GetFileAttributesW(path.c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES && attributes & FILE_ATTRIBUTE_READONLY &&
        SetFileAttributesW(path.c_str(), attributes & ~FILE_ATTRIBUTE_READONLY)) {
        if (change()) return true;
        SetFileAttributesW(path.c_str(), attributes);
    }
    SetLastError(error);
    return false;
}

std::optional<FileFacts> Classic(HANDLE file) {
    BY_HANDLE_FILE_INFORMATION info{};
    FILE_ATTRIBUTE_TAG_INFO tag{};
    FILE_STANDARD_INFO standard{};
    if (!GetFileInformationByHandle(file, &info) || !GetFileInformationByHandleEx(file, FileStandardInfo, &standard, sizeof standard)) return std::nullopt;
    if (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) GetFileInformationByHandleEx(file, FileAttributeTagInfo, &tag, sizeof tag);
    const auto time = [](FILETIME value) { return static_cast<UINT64>(value.dwHighDateTime) << 32 | value.dwLowDateTime; };
    return FileFacts{
        .id = static_cast<UINT64>(info.nFileIndexHigh) << 32 | info.nFileIndexLow,
        .size = static_cast<UINT64>(standard.EndOfFile.QuadPart),
        .allocated = static_cast<UINT64>(standard.AllocationSize.QuadPart),
        .accessed = time(info.ftLastAccessTime),
        .modified = time(info.ftLastWriteTime),
        .changed = time(info.ftLastWriteTime),
        .attributes = info.dwFileAttributes,
        .tag = tag.ReparseTag,
        .links = info.nNumberOfLinks,
        .mode = {}};
}

std::unique_ptr<BYTE[]> ReadReparse(const std::wstring& path) {
    const FileHandle file = OpenFileAt(path, FILE_READ_ATTRIBUTES, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT);
    if (!file) return nullptr;
    auto data = std::make_unique<BYTE[]>(kReparseRoom);
    DWORD length = 0;
    if (!DeviceIoControl(file.get(), FSCTL_GET_REPARSE_POINT, nullptr, 0, data.get(), kReparseRoom, &length, nullptr)) return nullptr;
    const auto* reparse = reinterpret_cast<const Reparse*>(data.get());
    if (length < kReparseHeader || reparse->length + kReparseHeader > length) {
        SetLastError(ERROR_INVALID_REPARSE_DATA);
        return nullptr;
    }
    return data;
}

// The way from the folder of `from` to `to`, both inside of `share`, with slashes.
std::wstring Relative(const std::wstring& from, const std::wstring& to, const std::wstring& share) {
    const std::size_t depth = static_cast<std::size_t>(std::count(from.begin() + static_cast<std::ptrdiff_t>(share.size()) + 1, from.end(), L'\\'));
    std::wstring way;
    for (std::size_t i = 0; i < depth; ++i) way += L"../";
    way += to.size() > share.size() ? to.substr(share.size() + 1) : std::wstring(L".");
    std::ranges::replace(way, L'\\', L'/');
    return way;
}

}  // namespace

bool IsLink(DWORD attributes, DWORD tag) noexcept { return attributes & FILE_ATTRIBUTE_REPARSE_POINT && IsReparseTagNameSurrogate(tag); }
bool FileFacts::link() const noexcept { return IsLink(attributes, tag); }

std::optional<FileFacts> Examine(HANDLE file) {
    Stat stat{};
    IO_STATUS_BLOCK status{};
    if (!Failed(NtQueryInformationFile(file, &status, &stat, sizeof stat, kLxStat))) return Facts(stat, true);
    // A handle without the right to read extended attributes still tells the rest.
    if (!Unknown(GetLastError()) && GetLastError() != ERROR_ACCESS_DENIED) return std::nullopt;
    if (!Failed(NtQueryInformationFile(file, &status, &stat, kStatSize, kStat))) return Facts(stat, false);
    return Classic(file);
}

std::optional<FileFacts> Examine(const std::wstring& path) {
    // Without opening the file: faster, and it works while another program keeps others out.
    std::wstring native = path;
    native[1] = L'?';  // \??\ is the same to the kernel as \\?\ here
    UNICODE_STRING name{
        .Length = static_cast<USHORT>(native.size() * sizeof(wchar_t)),
        .MaximumLength = static_cast<USHORT>(native.size() * sizeof(wchar_t)),
        .Buffer = native.data()};
    OBJECT_ATTRIBUTES object{};
    InitializeObjectAttributes(&object, &name, OBJ_CASE_INSENSITIVE, nullptr, nullptr);
    Stat stat{};
    IO_STATUS_BLOCK status{};
    if (native.size() < 0x7FFF && !Failed(NtQueryInformationByName(&object, &status, &stat, sizeof stat, kLxStat))) return Facts(stat, true);
    if (!Unknown(GetLastError())) return std::nullopt;
    const FileHandle file = OpenFileAt(path, FILE_READ_ATTRIBUTES | FILE_READ_EA, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT);
    return file ? Examine(file.get()) : std::nullopt;
}

FileHandle OpenFileAt(const std::wstring& path, DWORD access, DWORD disposition, DWORD flags) {
    return FileHandle(CreateFileW(
        path.c_str(), access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, disposition, FILE_FLAG_BACKUP_SEMANTICS | flags, nullptr));
}

bool KeepMode(HANDLE file, UINT32 mode) {
    struct {  // FILE_FULL_EA_INFORMATION
        ULONG next;
        UCHAR flags, nameLength;
        USHORT valueLength;
        char name[sizeof kModeName];
        BYTE value[sizeof mode];
    } attribute{.next = 0, .flags = 0, .nameLength = sizeof kModeName - 1, .valueLength = sizeof mode, .name = {}, .value = {}};
    static_assert(offsetof(decltype(attribute), value) == 8 + sizeof kModeName);
    std::memcpy(attribute.name, kModeName, sizeof kModeName);
    std::memcpy(attribute.value, &mode, sizeof mode);
    IO_STATUS_BLOCK status{};
    return !Failed(NtSetEaFile(file, &status, &attribute, sizeof attribute));
}

bool Remove(const std::wstring& path) {
    const FileHandle file = OpenFileAt(path, DELETE | FILE_READ_ATTRIBUTES, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT);
    if (!file) return false;
    FILE_DISPOSITION_INFO_EX now{FILE_DISPOSITION_FLAG_DELETE | FILE_DISPOSITION_FLAG_POSIX_SEMANTICS | FILE_DISPOSITION_FLAG_IGNORE_READONLY_ATTRIBUTE};
    if (SetFileInformationByHandle(file.get(), FileDispositionInfoEx, &now, sizeof now)) return true;
    if (!Unknown(GetLastError()) && GetLastError() != ERROR_ACCESS_DENIED) return false;
    FILE_DISPOSITION_INFO later{TRUE};
    const auto remove = [&] { return SetFileInformationByHandle(file.get(), FileDispositionInfo, &later, sizeof later) != FALSE; };
    return remove() || Unprotected(path, remove);
}

bool Rename(const std::wstring& from, const std::wstring& to, bool replace) {
    const FileHandle file = OpenFileAt(from, DELETE | FILE_READ_ATTRIBUTES, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT);
    if (!file) return false;
    const DWORD size = static_cast<DWORD>(sizeof(FILE_RENAME_INFO) + to.size() * sizeof(wchar_t));
    const auto data = std::make_unique<BYTE[]>(size);
    auto* const rename = reinterpret_cast<FILE_RENAME_INFO*>(data.get());
    rename->Flags = FILE_RENAME_FLAG_POSIX_SEMANTICS | kRenameReadOnlyToo | (replace ? FILE_RENAME_FLAG_REPLACE_IF_EXISTS : 0);
    rename->FileNameLength = static_cast<DWORD>(to.size() * sizeof(wchar_t));
    std::memcpy(rename->FileName, to.data(), rename->FileNameLength);
    if (SetFileInformationByHandle(file.get(), FileRenameInfoEx, rename, size)) return true;
    if (!Unknown(GetLastError()) && GetLastError() != ERROR_ACCESS_DENIED) return false;
    rename->Flags = 0;
    rename->ReplaceIfExists = replace;
    const auto again = [&] { return SetFileInformationByHandle(file.get(), FileRenameInfo, rename, size) != FALSE; };
    return again() || (replace && Unprotected(to, again));
}

std::optional<std::string> ReadLink(const std::wstring& path, const std::wstring& share) {
    const auto data = ReadReparse(path);
    if (!data) return std::nullopt;
    const auto& reparse = *reinterpret_cast<const Reparse*>(data.get());
    if (reparse.tag == kLxLink) {
        constexpr std::size_t kText = offsetof(Reparse, lx.text) - kReparseHeader;
        if (reparse.length <= kText) {
            SetLastError(ERROR_INVALID_REPARSE_DATA);
            return std::nullopt;
        }
        return std::string(reparse.lx.text, reparse.length - kText);
    }
    std::wstring target;
    const auto take = [&](const auto& link) {
        const std::size_t text = static_cast<std::size_t>(reinterpret_cast<const BYTE*>(link.text) - data.get()) - kReparseHeader;
        if (text + link.nameAt + link.nameLength > reparse.length) return false;
        target.assign(link.text + link.nameAt / sizeof(wchar_t), link.nameLength / sizeof(wchar_t));
        return true;
    };
    bool relative = false;
    if (reparse.tag == IO_REPARSE_TAG_SYMLINK) {
        if (!take(reparse.symlink)) {
            SetLastError(ERROR_INVALID_REPARSE_DATA);
            return std::nullopt;
        }
        relative = reparse.symlink.flags & 1;
    } else if (reparse.tag == IO_REPARSE_TAG_MOUNT_POINT) {
        if (!take(reparse.junction)) {
            SetLastError(ERROR_INVALID_REPARSE_DATA);
            return std::nullopt;
        }
    } else {
        SetLastError(ERROR_NOT_SUPPORTED);
        return std::nullopt;
    }
    if (!relative && target.starts_with(L"\\??\\")) target[1] = L'\\';
    if (!relative && target.size() > share.size() && target.back() == L'\\') target.pop_back();
    if (!relative && target.size() >= share.size() &&
        CompareStringOrdinal(target.c_str(), static_cast<int>(share.size()), share.c_str(), static_cast<int>(share.size()), TRUE) == CSTR_EQUAL &&
        (target.size() == share.size() || target[share.size()] == L'\\'))
        return ToUtf8(Relative(path, target, share));
    // Anywhere else in Windows: macOS cannot get there and shows a broken link.
    if (target.starts_with(L"\\\\?\\")) target.erase(0, 4);
    std::ranges::replace(target, L'\\', L'/');
    return ToUtf8(target);
}

bool MakeLink(const std::wstring& path, const std::string& target) {
    constexpr std::size_t kText = offsetof(Reparse, lx.text);
    if (target.empty() || kText + target.size() > kReparseRoom) {
        SetLastError(ERROR_FILENAME_EXCED_RANGE);
        return false;
    }
    const auto data = std::make_unique<BYTE[]>(kReparseRoom);
    auto& reparse = *reinterpret_cast<Reparse*>(data.get());
    reparse.tag = kLxLink;
    reparse.length = static_cast<USHORT>(kText - kReparseHeader + target.size());
    reparse.lx.version = 2;
    std::memcpy(reparse.lx.text, target.data(), target.size());
    FileHandle file = OpenFileAt(path, GENERIC_WRITE | DELETE, CREATE_NEW, FILE_FLAG_OPEN_REPARSE_POINT);
    if (!file) return false;
    DWORD length = 0;
    if (DeviceIoControl(file.get(), FSCTL_SET_REPARSE_POINT, data.get(), static_cast<DWORD>(kReparseHeader + reparse.length), nullptr, 0, &length, nullptr))
        return true;
    const DWORD error = GetLastError();
    file.reset();
    (void)Remove(path);  // it was made for the link
    SetLastError(error);
    return false;
}

std::optional<std::vector<Stream>> Streams(const std::wstring& path) {
    std::vector<Stream> streams;
    WIN32_FIND_STREAM_DATA data{};
    const HANDLE find = FindFirstStreamW(path.c_str(), FindStreamInfoStandard, &data, 0);
    if (find == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_HANDLE_EOF ? std::optional(streams) : std::nullopt;  // a folder has none of its own
    do {
        constexpr std::wstring_view kEnd = L":$DATA";
        const std::wstring_view name = data.cStreamName;  // ":name:$DATA"
        if (name.size() > kEnd.size() + 1 && name.ends_with(kEnd))
            streams.push_back({std::wstring(name.substr(1, name.size() - 1 - kEnd.size())), static_cast<UINT64>(data.StreamSize.QuadPart)});
    } while (FindNextStreamW(find, &data));
    const DWORD error = GetLastError();
    FindClose(find);
    if (error == ERROR_HANDLE_EOF) return streams;
    SetLastError(error);
    return std::nullopt;
}

std::optional<std::vector<Listed>> List(HANDLE directory) {
    constexpr DWORD kRoom = 64 * 1024;
    const auto room = std::make_unique_for_overwrite<UINT64[]>(kRoom / sizeof(UINT64));
    BYTE* const data = reinterpret_cast<BYTE*>(room.get());
    std::vector<Listed> files;
    for (auto what = FileIdBothDirectoryRestartInfo; GetFileInformationByHandleEx(directory, what, data, kRoom); what = FileIdBothDirectoryInfo)
        for (const BYTE* at = data;;) {
            const auto& entry = *reinterpret_cast<const FILE_ID_BOTH_DIR_INFO*>(at);
            files.push_back(
                {std::wstring(entry.FileName, entry.FileNameLength / sizeof(wchar_t)), static_cast<UINT64>(entry.FileId.QuadPart), entry.FileAttributes,
                 entry.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT ? entry.EaSize : 0});
            if (!entry.NextEntryOffset) break;
            at += entry.NextEntryOffset;
        }
    if (GetLastError() != ERROR_NO_MORE_FILES) return std::nullopt;
    return files;
}

}  // namespace WM::Share
