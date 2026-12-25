// WSmacOS © 2026 Marek Wesołowski - wesmar
// What a file server for macOS needs of NTFS and the other file systems of Windows: everything about
// a file in one call, permissions and symbolic links kept as WSL keeps them, extended attributes as
// streams, and replacing or removing a file while somebody has it open.
//
// Paths begin with \\?\ and are taken as they are. A failed call leaves its reason in GetLastError.
#pragma once
#include "support/Handle.h"
#include <Windows.h>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace WM::Share {

struct FileFacts {
    UINT64 id = 0;  // of the file in its volume, the same after a rename
    UINT64 size = 0, allocated = 0;
    UINT64 accessed = 0, modified = 0, changed = 0;  // FILETIME
    DWORD attributes = 0, tag = 0, links = 1;
    std::optional<UINT32> mode;  // the permissions kept with the file, if any

    [[nodiscard]] bool directory() const noexcept { return attributes & FILE_ATTRIBUTE_DIRECTORY && !link(); }
    // Leads somewhere else: a symbolic link of Windows or WSL, a junction.
    [[nodiscard]] bool link() const noexcept;
};

[[nodiscard]] std::optional<FileFacts> Examine(const std::wstring& path);  // of a link: of itself
[[nodiscard]] std::optional<FileFacts> Examine(HANDLE file);  // the mode needs FILE_READ_EA

[[nodiscard]] FileHandle OpenFileAt(const std::wstring& path, DWORD access, DWORD disposition = OPEN_EXISTING, DWORD flags = 0);

[[nodiscard]] bool KeepMode(HANDLE file, UINT32 mode);  // needs FILE_WRITE_EA
[[nodiscard]] bool Remove(const std::wstring& path);    // the name goes at once, an open file lives on
[[nodiscard]] bool Rename(const std::wstring& from, const std::wstring& to, bool replace);

// The text of a link as macOS reads it. `share` is the folder it may point into with a full path.
[[nodiscard]] std::optional<std::string> ReadLink(const std::wstring& path, const std::wstring& share);
// A link WSL understands and Windows does not follow, so that none made in macOS leads out of a shared folder.
[[nodiscard]] bool MakeLink(const std::wstring& path, const std::string& target);

struct Stream {
    std::wstring name;
    UINT64 size;
};
// Without the contents of the file. nullopt when the file system has no streams.
[[nodiscard]] std::optional<std::vector<Stream>> Streams(const std::wstring& path);

struct Listed {
    std::wstring name;
    UINT64 id;
    DWORD attributes, tag;
};
[[nodiscard]] std::optional<std::vector<Listed>> List(HANDLE directory);  // "." and ".." too

[[nodiscard]] bool IsLink(DWORD attributes, DWORD tag) noexcept;

}  // namespace WM::Share
