// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "setup/Removal.h"
#include "apps/MacApps.h"
#include "apps/Shortcut.h"
#include "bridges/Clipboard.h"
#include "support/Handle.h"
#include "support/Journal.h"
#include "support/Settings.h"
#include "support/Text.h"
#include "usb/Inventory.h"
#include "vmm/MachineProcess.h"
#include "vmm/Store.h"
#include <Windows.h>
#include <vector>

namespace WM::Setup {
namespace {

namespace fs = std::filesystem;

std::uint64_t BytesOf(const fs::path& path) {
    std::error_code error;
    const auto one = [&](const fs::path& file) -> std::uint64_t {
        DWORD high = 0;
        const DWORD low = GetCompressedFileSizeW(file.c_str(), &high);
        return low == INVALID_FILE_SIZE && GetLastError() != NO_ERROR ? 0 : static_cast<std::uint64_t>(high) << 32 | low;
    };
    if (!fs::is_directory(path, error)) return one(path);
    std::uint64_t bytes = 0;
    for (fs::recursive_directory_iterator item(path, error), end; !error && item != end; item.increment(error))
        if (item->is_regular_file(error)) bytes += one(item->path());
    return bytes;
}

}  // namespace

std::vector<fs::path> FilesOf(const fs::path& folder) {
    const Vmm::Files files(folder);
    return {files.systemDisk, files.setup, files.bootDisk, files.uefi, files.start, files.identity, Apps::FolderOf(folder)};
}

std::uint64_t Removable(const fs::path& folder) {
    std::uint64_t bytes = 0;
    for (const fs::path& path : FilesOf(folder)) bytes += BytesOf(path);
    return bytes;
}

Result<> Remove(const fs::path& folder) {
    // Held meanwhile, so that no machine starts from what is being deleted.
    const Vmm::Claim running;
    if (!running) return Fail(Text::Get(IDS_REMOVE_RUNNING));
    return Delete(folder);
}

// When something holds the disk of macOS, which comes first, nothing else is gone yet.
Result<> Delete(const fs::path& folder) {
    for (const fs::path& path : FilesOf(folder)) {
        std::error_code error;
        fs::remove_all(path, error);  // what is not there is no error, and links are not followed
        if (error) return Fail(ErrorText(path.wstring(), static_cast<unsigned long>(error.value())));
    }
    DeleteEmpty(folder);
    return {};
}

void DeleteEmpty(const fs::path& folder) {
    if (GetFileAttributesW(folder.c_str()) & FILE_ATTRIBUTE_REPARSE_POINT) return;  // also when it is not there
    RemoveDirectoryW(folder.c_str());
}

void ForgetUser() {
    Apps::RemoveShortcuts();
    Usb::ReturnOthers({});
    Settings::RemoveAll();
    std::error_code ignored;
    fs::remove_all(Journal::Folder(), ignored);
    fs::remove_all(Bridges::Clipboard::Room(), ignored);
    fs::remove(Journal::Folder().parent_path(), ignored);
}

}  // namespace WM::Setup
