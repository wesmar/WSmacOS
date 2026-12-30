// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "vmm/Store.h"
#include "support/Common.h"
#include "support/Config.h"
#include "support/Json.h"
#include "support/Settings.h"
#include <Windows.h>
#include <ShlObj.h>
#include <algorithm>
#include <fstream>
#include <iterator>

#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")

namespace WM::Vmm {
namespace {

constexpr wchar_t kFolder[] = L"MachineFolder", kMemory[] = L"MemoryMB", kProcessors[] = L"Processors", kFolders[] = L"SharedFolders",
                  kCard[] = L"GraphicsCard", kClipboard[] = L"SharedClipboard", kDrive[] = L"Drive", kCamera[] = L"Camera", kMicrophone[] = L"Microphone",
                  kLocation[] = L"Location", kNotices[] = L"Notifications", kCards[] = L"CardReader", kUsb[] = L"UsbDevices", kBluetooth[] = L"Bluetooth",
                  kKeeps[] = L"KeepRunning";
constexpr wchar_t kReadOnly = L'<';  // in front of a shared folder: no path begins so

std::filesystem::path DefaultFolder() { return KnownFolder(FOLDERID_ProgramData) / (Config::kAppTitle + Settings::Trial()); }

// The largest one offered up to `most`, or the smallest.
template <std::size_t N>
std::uint32_t Offered(const std::uint32_t (&all)[N], std::uint64_t most) {
    const auto above = std::ranges::upper_bound(all, most);
    return above == std::begin(all) ? *above : *std::prev(above);
}

std::uint64_t BytesOnDrive(const std::filesystem::path& path) {
    DWORD high = 0;
    const DWORD low = GetCompressedFileSizeW(path.c_str(), &high);
    if (low == INVALID_FILE_SIZE && GetLastError() != NO_ERROR) return 0;
    return static_cast<std::uint64_t>(high) << 32 | low;
}

std::uint64_t BytesInside(const std::filesystem::path& folder) {
    std::uint64_t bytes = 0;
    std::error_code error;
    for (std::filesystem::recursive_directory_iterator item(folder, error), end; !error && item != end; item.increment(error))
        if (item->is_regular_file(error)) bytes += item->file_size(error);
    return error ? 0 : bytes;
}

// Of the program; a copy in the folder of the machine is for trying another one.
std::filesystem::path OfProgram(const std::filesystem::path& folder, const wchar_t* name) {
    std::error_code ignored;
    if (auto own = folder / name; std::filesystem::exists(own, ignored)) return own;
    return std::filesystem::path(ModulePath()).parent_path() / name;
}

}  // namespace

// Half less 2 GB for our own work and the graphics card's: 6 of 16 GB, 12 of 32 GB, and 16 GB is plenty for macOS.
std::uint32_t DefaultMemoryMb() {
    constexpr std::uint64_t kGigabyte = 1ull << 30, kOurs = 2, kPlenty = 16;
    MEMORYSTATUSEX memory{sizeof memory};
    GlobalMemoryStatusEx(&memory);
    const std::uint64_t half = (memory.ullTotalPhys + kGigabyte - 1) / kGigabyte / 2;  // the firmware keeps a part of the last one
    return Offered(kMemorySizesGb, std::clamp(half, kOurs, kPlenty + kOurs) - kOurs) * 1024;
}

std::uint32_t FittingMemoryMb(std::uint32_t wanted) {
    constexpr std::uint64_t kSpared = 3072;  // for what is opened in Windows later
    MEMORYSTATUSEX memory{sizeof memory};
    GlobalMemoryStatusEx(&memory);
    const std::uint64_t free = memory.ullAvailPhys >> 20;
    // Whole gigabytes, not only the sizes of the menu: with 14 GB free macOS gets 11 of the 12 it should have, not 8.
    const std::uint64_t fits = std::max<std::uint64_t>((std::max(free, kSpared) - kSpared) / 1024, kMemorySizesGb[0]) * 1024;
    return static_cast<std::uint32_t>(std::min<std::uint64_t>(wanted, fits));
}

std::uint32_t DefaultProcessors() {
    const DWORD all = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    return Offered(kProcessorCounts, std::max(all / 2, std::min(all, 2ul)));
}

Files::Files(const std::filesystem::path& folder)
    : identity(folder / L"machine.json"),
      bootDisk(folder / L"boot.vhd"),
      systemDisk(folder / L"macos.vhdx"),
      uefi(folder / L"uefi.vmgs"),
      start(folder / L"start.json"),
      setup(folder / L"setup"),
      newDisk(setup / L"macos.vhdx") {}

bool Installed(const std::filesystem::path& folder) {
    std::error_code ignored;
    return std::filesystem::exists(Files(folder).systemDisk, ignored);
}

std::filesystem::path BootFiles(const std::filesystem::path& folder) { return OfProgram(folder, L"boot"); }
std::filesystem::path GraphicsLibrary(const std::filesystem::path& folder) { return OfProgram(folder, Config::kGraphicsLibrary); }

Store Store::Load() {
    Store store;
    const std::wstring folder = Settings::Read(kFolder);
    store.m_folder = folder.empty() ? DefaultFolder() : std::filesystem::path(folder);
    store.m_memoryMb = Settings::ReadDword(kMemory, 0) & ~1u;
    if (store.m_memoryMb) store.m_memoryMb = std::clamp(store.m_memoryMb, 2048u, 1u << 20);
    store.m_processors = std::min(Settings::ReadDword(kProcessors, 0), GetActiveProcessorCount(ALL_PROCESSOR_GROUPS));
    store.m_card = Settings::Read(kCard);
    store.m_clipboard = Settings::ReadDword(kClipboard, 1) != 0;
    store.m_drive = Settings::ReadDword(kDrive, 0) != 0;
    store.m_camera = Settings::ReadDword(kCamera, 1) != 0;
    store.m_microphone = Settings::ReadDword(kMicrophone, 1) != 0;
    store.m_location = Settings::ReadDword(kLocation, 1) != 0;
    store.m_notices = Settings::ReadDword(kNotices, 1) != 0;
    store.m_cards = Settings::ReadDword(kCards, 0) != 0;
    store.m_bluetooth = Settings::ReadDword(kBluetooth, 0) != 0;
    store.m_usb = Settings::ReadList(kUsb);
    store.m_keeps = Settings::ReadDword(kKeeps, 0) != 0;
    for (std::wstring& item : Settings::ReadList(kFolders)) {
        const bool readOnly = item.front() == kReadOnly;
        store.m_folders.push_back({item.substr(readOnly), readOnly});
    }
    return store;
}

void Store::SetFolder(const std::filesystem::path& folder) {
    m_folder = folder;
    Settings::Write(kFolder, folder.wstring());
}

void Store::SetMemory(std::uint32_t megabytes) {
    m_memoryMb = megabytes;
    Settings::WriteDword(kMemory, megabytes);
}

void Store::SetProcessors(std::uint32_t count) {
    m_processors = count;
    Settings::WriteDword(kProcessors, count);
}

void Store::SetCard(std::wstring id) {
    m_card = std::move(id);
    Settings::Write(kCard, m_card);
}

void Store::SetClipboard(bool shared) {
    m_clipboard = shared;
    Settings::WriteDword(kClipboard, shared);
}

void Store::SetDrive(bool mapped) {
    m_drive = mapped;
    Settings::WriteDword(kDrive, mapped);
}

void Store::SetCamera(bool given) {
    m_camera = given;
    Settings::WriteDword(kCamera, given);
}

void Store::SetMicrophone(bool given) {
    m_microphone = given;
    Settings::WriteDword(kMicrophone, given);
}

void Store::SetLocation(bool given) {
    m_location = given;
    Settings::WriteDword(kLocation, given);
}

void Store::SetNotices(bool given) {
    m_notices = given;
    Settings::WriteDword(kNotices, given);
}

void Store::SetCards(bool given) {
    m_cards = given;
    Settings::WriteDword(kCards, given);
}

void Store::SetBluetooth(bool given) {
    m_bluetooth = given;
    Settings::WriteDword(kBluetooth, given);
}

void Store::SetUsb(const std::wstring& id, bool given) {
    std::erase(m_usb, id);
    if (given) m_usb.push_back(id);
    Settings::WriteList(kUsb, m_usb);
}

void Store::SetKeeps(bool keeps) {
    m_keeps = keeps;
    Settings::WriteDword(kKeeps, keeps);
}

void Store::SetFolders(std::vector<Share::Wanted> folders) {
    m_folders = std::move(folders);
    std::vector<std::wstring> items;
    for (const Share::Wanted& folder : m_folders) items.push_back((folder.readOnly ? std::wstring(1, kReadOnly) : L"") + folder.path);
    Settings::WriteList(kFolders, items);
}

std::wstring Store::version() const {
    std::ifstream in(Files(m_folder).start, std::ios::binary);
    const std::string text(std::istreambuf_iterator<char>(in), {});
    const auto all = Json::Parse(text);
    return all && all->IsObject() ? all->StringOr(kVersion) : std::wstring();
}

std::vector<Part> Store::Parts() const {
    std::vector<Part> parts{
        {Part::Id::Drivers, BootFiles(m_folder)}, {Part::Id::SystemDisk, Files(m_folder).systemDisk}, {Part::Id::Graphics, GraphicsLibrary(m_folder)}};
    for (Part& part : parts) part.bytes = part.id == Part::Id::Drivers ? BytesInside(part.path) : BytesOnDrive(part.path);
    return parts;
}

}  // namespace WM::Vmm
