// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "setup/Relocation.h"
#include "apps/Shortcut.h"
#include "setup/Removal.h"
#include "support/Handle.h"
#include "support/Text.h"
#include <Windows.h>
#include <algorithm>
#include <numeric>
#include <ranges>
#include <vector>

namespace WM::Setup {
namespace {

namespace fs = std::filesystem;

constexpr std::uint64_t kSpared = 1ull << 30, kUncached = 64ull << 20;
constexpr wchar_t kUnfinished[] = L".part";

std::unexpected<std::wstring> Failed(const fs::path& path, DWORD error) { return Fail(ErrorText(path.wstring(), error)); }

// Links and drives that are mounted in folders are followed.
std::wstring DriveOf(const fs::path& path) {
    wchar_t root[MAX_PATH]{};
    return GetVolumePathNameW(path.c_str(), root, MAX_PATH) ? root : std::wstring();
}

std::wstring VolumeOf(const fs::path& path) {
    wchar_t name[64]{};
    return GetVolumeNameForVolumeMountPointW(DriveOf(path).c_str(), name, static_cast<DWORD>(std::size(name))) ? name : std::wstring();
}

struct Item {
    fs::path from, to;
    std::uint64_t bytes = 0;
};

// All but the boot disk, which every start makes anew; the disk of macOS comes last.
std::vector<Item> ItemsOf(const fs::path& from, const fs::path& to) {
    std::vector<Item> items;
    std::error_code ignored;
    for (const fs::path& path : FilesOf(from) | std::views::reverse)
        if (path != Vmm::Files(from).bootDisk && fs::exists(path, ignored)) items.push_back({path, to / path.lexically_relative(from)});
    return items;
}

// The files inside, instead of the folders.
Result<std::vector<Item>> Unfolded(const std::vector<Item>& items) {
    std::vector<Item> files;
    std::error_code error;
    for (const Item& item : items) {
        if (!fs::is_directory(item.from)) {
            files.push_back(item);
            continue;
        }
        for (fs::recursive_directory_iterator inside(item.from, error), end; !error && inside != end; inside.increment(error))
            if (inside->is_regular_file()) files.push_back({inside->path(), item.to / inside->path().lexically_relative(item.from)});
        if (error) return Failed(item.from, static_cast<DWORD>(error.value()));
    }
    for (Item& file : files) {
        file.bytes = fs::file_size(file.from, error);
        if (error) return Failed(file.from, static_cast<DWORD>(error.value()));
    }
    return files;
}

struct Copying {
    const std::function<void(double)>& told;
    HANDLE stop[2];
    std::uint64_t all = 1, before = 0;

    static DWORD CALLBACK On(LARGE_INTEGER, LARGE_INTEGER copied, LARGE_INTEGER, LARGE_INTEGER, DWORD, DWORD, HANDLE, HANDLE, void* self) {
        const auto& me = *static_cast<const Copying*>(self);
        if (WaitForMultipleObjects(static_cast<DWORD>(std::size(me.stop)), me.stop, FALSE, 0) != WAIT_TIMEOUT) return PROGRESS_CANCEL;
        me.told(static_cast<double>(me.before + static_cast<std::uint64_t>(copied.QuadPart)) / static_cast<double>(me.all));
        return PROGRESS_CONTINUE;
    }
};

// The name of the disk of macOS appears there only when the disk is complete.
Result<> Copy(const std::vector<Item>& files, Copying& state) {
    for (const Item& file : files) {
        std::error_code error;
        fs::create_directories(file.to.parent_path(), error);
        if (error) return Failed(file.to.parent_path(), static_cast<DWORD>(error.value()));
        const fs::path part = file.to.wstring() + kUnfinished;
        if (!CopyFileExW(file.from.c_str(), part.c_str(), Copying::On, &state, nullptr, file.bytes > kUncached ? COPY_FILE_NO_BUFFERING : 0)) {
            const DWORD failed = GetLastError();
            DeleteFileW(part.c_str());
            return failed == ERROR_REQUEST_ABORTED ? Fail(Text::Format(IDS_MOVE_STOPPED, file.from.parent_path().wstring())) : Failed(file.to, failed);
        }
        const FileHandle copy(CreateFileW(part.c_str(), GENERIC_WRITE | DELETE, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr));
        if (!copy || !FlushFileBuffers(copy.get())) return Failed(part, GetLastError());
        state.before += file.bytes;
    }
    for (const Item& file : files)
        if (!MoveFileExW((file.to.wstring() + kUnfinished).c_str(), file.to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            return Failed(file.to, GetLastError());
    return {};
}

// What a copy that failed left there.
void Discard(const std::vector<Item>& files, const fs::path& to) {
    std::error_code ignored;
    for (const Item& file : files) {
        fs::remove(file.to.wstring() + kUnfinished, ignored);
        fs::remove(file.to, ignored);
        for (fs::path folder = file.to.parent_path(); folder != to && fs::remove(folder, ignored); folder = folder.parent_path()) {}
    }
    DeleteEmpty(to);
}

Result<> Rename(const std::vector<Item>& items) {
    for (std::size_t done = 0; done < items.size(); ++done) {
        if (MoveFileExW(items[done].from.c_str(), items[done].to.c_str(), MOVEFILE_WRITE_THROUGH)) continue;
        const DWORD error = GetLastError();
        const fs::path failed = items[done].from;
        while (done--) MoveFileExW(items[done].to.c_str(), items[done].from.c_str(), MOVEFILE_WRITE_THROUGH);
        return Failed(failed, error);
    }
    return {};
}

}  // namespace

Result<> CanMove(const fs::path& from, const fs::path& to) {
    std::error_code ignored;
    if (fs::equivalent(from, to, ignored)) return Fail(Text::Format(IDS_MOVE_SAME, to.wstring()));
    if (Removable(to)) return Fail(Text::Format(IDS_MOVE_OCCUPIED, to.wstring()));
    const std::wstring drive = DriveOf(to);
    DWORD features = 0;
    if (drive.empty() || GetDriveTypeW(drive.c_str()) == DRIVE_REMOTE ||
        !GetVolumeInformationW(drive.c_str(), nullptr, 0, nullptr, nullptr, &features, nullptr, 0) || !(features & FILE_PERSISTENT_ACLS) ||
        (features & FILE_READ_ONLY_VOLUME))
        return Fail(Text::Format(IDS_MOVE_DRIVE, drive.empty() ? to.wstring() : drive));
    if (VolumeOf(from) == VolumeOf(to)) return {};
    ULARGE_INTEGER free{};
    const std::uint64_t needed = Removable(from) + kSpared;
    if (GetDiskFreeSpaceExW(drive.c_str(), &free, nullptr, nullptr) && free.QuadPart < needed)
        return Fail(Text::Format(IDS_MOVE_SPACE, FormatBytes(needed), FormatBytes(free.QuadPart)));
    return {};
}

Result<> Move(Vmm::Store& store, const fs::path& to, const std::function<void(double)>& told, const Vmm::Requests& requests) {
    const fs::path from = store.folder();
    if (auto can = CanMove(from, to); !can) return can;
    std::error_code error;
    fs::create_directories(to, error);
    if (error) return Failed(to, static_cast<DWORD>(error.value()));
    const std::vector<Item> items = ItemsOf(from, to);
    if (VolumeOf(from) == VolumeOf(to)) {
        if (auto renamed = Rename(items); !renamed) {
            DeleteEmpty(to);
            return renamed;
        }
    } else {
        const auto files = Unfolded(items);
        if (!files) return Fail(files.error());
        Copying state{told, {requests.turnOff, requests.cut}};
        state.all = std::max<std::uint64_t>(
            1, std::transform_reduce(files->begin(), files->end(), std::uint64_t{0}, std::plus(), [](const Item& file) { return file.bytes; }));
        if (auto copied = Copy(*files, state); !copied) {
            Discard(*files, to);
            return copied;
        }
    }
    store.SetFolder(to);
    Apps::RepointShortcuts(from, to);
    return Delete(from);
}

}  // namespace WM::Setup
