// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "setup/Bootable.h"
#include "image/DiskImage.h"
#include "image/HfsVolume.h"
#include "image/VirtualDisk.h"
#include "support/Journal.h"
#include "support/Plist.h"
#include "support/Text.h"
#include <algorithm>
#include <cstring>
#include <format>

namespace WM::Setup {
namespace {

using Bytes = std::vector<std::uint8_t>;
using View = std::span<const std::uint8_t>;
using Image::AppleDisk;
using Role = AppleDisk::Role;

constexpr std::string_view kKernel = "System/Library/KernelCollections/BootKernelExtensions.kc",
                           kSettings = "Library/Preferences/SystemConfiguration/com.apple.Boot.plist",
                           kVersion = "System/Library/CoreServices/SystemVersion.plist";
constexpr std::string_view kSeal = "usr/standalone/OS.dmg.root_hash", kSealManifest = "usr/standalone/OS.dmg.root_hash.x86legacyap.im4m";
constexpr std::size_t kNumberLength = 36;  // "ED8DC5B6-58EC-4B29-83E5-042C87F1061A"

// The volume and the file that a device path of UEFI names.
struct Place { std::string volume, file; };

Place Read(View path) {
    constexpr std::uint8_t kMedia = 4, kVendor = 3, kFile = 4;
    constexpr std::uint8_t kApfsVolume[]{0xF7, 0xFC, 0x74, 0xBE, 0x7C, 0x0B, 0xF3, 0x49, 0x91, 0x47, 0x01, 0xF4, 0x04, 0x2E, 0x68, 0x42};
    Place place;
    while (path.size() >= 4) {
        const std::size_t size = path[2] | path[3] << 8;
        if (size < 4 || size > path.size()) break;
        const View inside = path.subspan(4, size - 4);
        if (path[0] == kMedia && path[1] == kVendor && inside.size() == 32 && std::ranges::equal(inside.first(16), kApfsVolume)) {
            const auto b = inside.subspan(16);
            place.volume = std::format(
                "{:02X}{:02X}{:02X}{:02X}-{:02X}{:02X}-{:02X}{:02X}-{:02X}{:02X}-{:02X}{:02X}{:02X}{:02X}{:02X}{:02X}", b[3], b[2], b[1], b[0], b[5], b[4],
                b[7], b[6], b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
        }
        if (path[0] == kMedia && path[1] == kFile) {
            std::wstring name(inside.size() / sizeof(wchar_t), L'\0');
            std::memcpy(name.data(), inside.data(), name.size() * sizeof(wchar_t));
            place.file = ToUtf8(name.c_str());
            std::ranges::replace(place.file, '\\', '/');
        }
        path = path.subspan(size);
    }
    return place;
}

// The contents of an Image4 payload: SEQUENCE { "IM4P", type, description, OCTET STRING }.
View Payload(View image) {
    const auto open = [&](View& from) {  // the tag of the first element, whose contents are taken out of `from`
        if (from.size() < 2) return std::pair{0, View()};
        const int tag = from[0], count = from[1] & 0x80 ? from[1] & 0x7F : 0;
        std::size_t size = count ? 0 : from[1];
        if (count > 4 || from.size() < 2u + count) return std::pair{0, View()};
        for (int i = 0; i < count; ++i) size = size << 8 | from[2 + i];
        if (size > from.size() - 2 - count) return std::pair{0, View()};
        const View inside = from.subspan(2 + count, size);
        from = from.subspan(2 + count + size);
        return std::pair{tag, inside};
    };
    View all = open(image).second;
    for (int i = 0; i < 3; ++i) (void)open(all);
    const auto [tag, data] = open(all);
    return tag == 4 ? data : View();
}

// The name that the sealed snapshot of the system has.
std::string SnapshotOf(View seal) {
    constexpr std::size_t kHash = 16, kSizeAt = 12, kMost = 64;
    const View data = Payload(seal);
    std::uint32_t size = 0;
    if (data.size() < kHash) return {};
    std::memcpy(&size, data.data() + kSizeAt, sizeof size);
    if (!size || size > kMost || size > data.size() - kHash) return {};
    std::string name = "com.apple.os.update-";
    for (const std::uint8_t byte : data.subspan(kHash, size)) name += std::format("{:02X}", byte);
    return name;
}

std::unexpected<std::wstring> Nothing(const std::filesystem::path& where) { return Fail(Text::Format(IDS_START_NOTHING, where.wstring())); }

Plist SettingsIn(const AppleDisk& disk, const AppleDisk::Volume& start, const std::string& file) {
    const auto text = disk.Read(start, file);
    return text ? Plist::Parse({reinterpret_cast<const char*>(text->data()), text->size()}) : Plist();
}

// The volume "Preboot" has a folder for each system, by its number: the one that the value names, or the first.
std::string FolderOf(const AppleDisk& disk, const AppleDisk::Volume& start, const Place& wanted) {
    const auto all = disk.List(start, {}).value_or(std::vector<AppleDisk::Entry>());
    const auto system = [&](const AppleDisk::Entry& entry) {
        return entry.folder && entry.name.size() == kNumberLength && disk.Find(start, entry.name + "/boot/" + std::string(kKernel));
    };
    if (wanted.volume == start.id)
        for (const auto& entry : all)
            if (wanted.file.starts_with("/" + entry.name + "/") && system(entry)) return entry.name;
    const auto first = std::ranges::find_if(all, system);
    return first == all.end() ? std::string() : first->name;
}

std::optional<Bootable> TakeSystem(const AppleDisk& disk, const AppleDisk::Volume& start, const std::string& folder) {
    auto kernel = disk.Read(start, folder + "/boot/" + std::string(kKernel));
    if (!kernel) return std::nullopt;
    return Bootable{
        .kernel = std::move(*kernel), .volume = folder, .arguments = SettingsIn(disk, start, folder + "/" + std::string(kSettings))["Kernel Flags"].text};
}

// Apple has two boot loaders, and each one says its name. The one for Recovery and the installer opens everything that
// System Integrity Protection guards; without that `startosinstall` refuses any disk but the one it runs from.
bool IsForBase(const std::optional<Bytes>& loader) {
    constexpr std::string_view kName = "\"DisplayName\":\"bootbase.efi\"";
    return loader && !std::ranges::search(*loader, kName, {}, {}, [](char c) { return static_cast<std::uint8_t>(c); }).empty();
}

// Apple's installer and an update put a kernel of their own beside a boot loader of their own, with a file that says
// which one it is and what the kernel does next. With a "Root UUID" it finds its system on that volume, the one with
// the data of the user. Without one this is the new macOS, which prepares its disks once more before its first start.
// The installer has the kernel here too, an update of a running macOS only on the volume with the data.
std::optional<Bootable> TakeInstaller(const AppleDisk& disk, const AppleDisk::Volume& start, const Place& wanted) {
    if (wanted.volume != start.id || wanted.file.size() < kNumberLength + 2) return std::nullopt;
    const std::string folder = wanted.file.substr(1, wanted.file.rfind('/') - 1), system = wanted.file.substr(1, kNumberLength);
    const Plist settings = SettingsIn(disk, start, folder + "/com.apple.Boot.plist");
    std::string cache = settings["Kernel Cache"].text;
    if (cache.empty()) return std::nullopt;
    std::ranges::replace(cache, '\\', '/');
    const std::string& root = settings["Root UUID"].text;
    auto kernel = disk.Read(start, system + "/" + cache);
    if (!kernel) kernel = disk.Read(start, cache);
    if (!kernel) kernel = disk.Read(start, folder + "/" + cache.substr(cache.rfind('/') + 1));
    if (const auto data = std::ranges::find(disk.volumes(), root, &AppleDisk::Volume::id); !kernel && data != disk.volumes().end())
        kernel = disk.Read(*data, cache);
    if (!kernel) return std::nullopt;
    return Bootable{
        .kernel = std::move(*kernel),
        .volume = root.empty() ? system : root,
        .group = root.empty(),
        .arguments = settings["Kernel Flags"].text,
        .base = IsForBase(disk.Read(start, wanted.file.substr(1)))};
}

}  // namespace

Result<Bootable> FindSystem(const std::filesystem::path& file, View wanted) {
    const auto virtualDisk = Image::VirtualDisk::Open(file);
    if (!virtualDisk) return Fail(virtualDisk.error());
    const auto disk = AppleDisk::Open(*virtualDisk, file.wstring());
    if (!disk) return Fail(disk.error());
    const AppleDisk::Volume* const start = disk->Find(Role::kStart);
    if (!start) return Nothing(file);
    const Place place = Read(wanted);
    auto found = TakeInstaller(*disk, *start, place);
    const bool usual = place.file.empty() || place.file.ends_with("/System/Library/CoreServices/boot.efi");
    Journal::Write(FromUtf8(
        std::format(
            "start: {} from {}, {}", place.file, place.volume,
            found   ? "the installer: " + found->arguments
            : usual ? "the installed macOS"
                    : "NOT THERE, so the installed macOS")));
    if (found && !found->group) return std::move(*found);
    const std::string folder = FolderOf(*disk, *start, place);
    if (folder.empty()) return Nothing(file);
    if (!found) found = TakeSystem(*disk, *start, folder);
    if (!found) return Nothing(file);
    // The password for an encrypted volume is asked for by Apple's boot loader.
    if (std::ranges::any_of(disk->volumes(), [&](const AppleDisk::Volume& one) { return one.group == folder && one.encrypted; }))
        return Fail(Text::Get(IDS_START_VAULT));
    if (auto seal = disk->Read(*start, folder + "/" + std::string(kSeal))) {
        found->snapshot = SnapshotOf(*seal);
        found->rootHash = std::move(*seal);
    }
    if (auto manifest = disk->Read(*start, folder + "/" + std::string(kSealManifest))) found->manifest = std::move(*manifest);
    const Plist version = SettingsIn(*disk, *start, folder + "/" + std::string(kVersion));
    if (const std::string& number = version["ProductVersion"].text; !number.empty())
        found->version = std::format("{} ({})", number, version["ProductBuildVersion"].text);
    return std::move(*found);
}

Result<Bootable> FindRecovery(const std::filesystem::path& file, View wanted) {
    const auto virtualDisk = Image::VirtualDisk::Open(file);
    if (!virtualDisk) return Fail(virtualDisk.error());
    const auto disk = AppleDisk::Open(*virtualDisk, file.wstring());
    if (!disk) return Fail(disk.error());
    const AppleDisk::Volume *const start = disk->Find(Role::kStart), *const recovery = disk->Find(Role::kRecovery);
    if (!start || !recovery) return Nothing(file);
    auto pieces = disk->Find(*recovery, FolderOf(*disk, *start, Read(wanted)) + "/BaseSystem.dmg");
    if (!pieces) return Nothing(file);

    // It is a disk with volumes of its own.
    const auto packed = std::make_shared<Image::ReadablePieces>(*virtualDisk, *pieces);
    const auto image = Image::DiskImage::Open(packed, file.wstring());
    if (!image) return Fail(image.error());
    const auto inside = AppleDisk::Open(*image, file.wstring());
    if (!inside) return Fail(inside.error());
    const AppleDisk::Volume* const own = inside->Find(Role::kStart);
    const std::string folder = own ? FolderOf(*inside, *own, {}) : std::string();
    auto found = folder.empty() ? std::nullopt : TakeSystem(*inside, *own, folder);
    if (!found) return Nothing(file);
    found->base = true;
    found->pieces = std::move(*pieces);
    found->disk = disk->id();
    found->imageBytes = packed->size();
    return std::move(*found);
}

Result<Bootable> OpenRecovery(const std::filesystem::path& file) {
    const auto packed = Image::ReadableFile::Open(file);
    if (!packed) return Fail(packed.error());
    const auto image = Image::DiskImage::Open(*packed, file.wstring());
    if (!image) return Fail(image.error());
    for (const std::uint64_t at : (*image)->partitions()) {
        const auto volume = Image::HfsVolume::Open(*image, at);
        auto kernel = volume ? volume->Read(kKernel) : std::nullopt;
        if (kernel)
            return Bootable{.kernel = std::move(*kernel), .volume = volume->id(), .group = false, .base = true, .image = file, .imageBytes = (*packed)->size()};
    }
    return Nothing(file);
}

}  // namespace WM::Setup
