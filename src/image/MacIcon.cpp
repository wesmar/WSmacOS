// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "image/MacIcon.h"
#include "image/AppleDisk.h"
#include "image/DiskImage.h"
#include "image/HfsVolume.h"
#include "image/Inflate.h"
#include "image/PropertyList.h"
#include "image/Xar.h"
#include "image/Xz.h"
#include <algorithm>
#include <bit>
#include <charconv>
#include <cstring>
#include <functional>
#include <map>
#include <string>
#include <string_view>

namespace WM::Image {
namespace {

using Bytes = std::vector<std::uint8_t>;
using View = std::span<const std::uint8_t>;

constexpr std::uint64_t kMostPicture = 32u << 20;  // of one file that is taken into memory
constexpr std::uint64_t kMostPayload = 512u << 20, kMostPayloads = 1u << 30;  // so much of a package is looked through, unpacked: of one part of it, and of all
constexpr std::string_view kContents = "/Contents/", kResources = "/Contents/Resources/", kList = "/Contents/Info.plist";

template <class T>
T Big(View from, std::size_t at) {  // 0 behind the end
    T value{};
    if (at <= from.size() && from.size() - at >= sizeof value) std::memcpy(&value, from.data() + at, sizeof value);
    return std::byteswap(value);
}

template <class T>
T Little(View from, std::size_t at) { return std::byteswap(Big<T>(from, at)); }

bool EndsWith(std::string_view text, std::string_view end) {
    const auto small = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; };
    return text.size() >= end.size() && std::ranges::equal(text.substr(text.size() - end.size()), end, {}, small);
}

// --- Icon files -----------------------------------------------------------------------------------------------------------------

constexpr std::uint32_t Kind(const char (&name)[5]) {
    return static_cast<std::uint32_t>(name[0]) << 24 | static_cast<std::uint32_t>(name[1]) << 16 | static_cast<std::uint32_t>(name[2]) << 8 |
           static_cast<std::uint32_t>(name[3]);
}

// The old kinds: the colors one after the other, each packed on its own, and the share in a part for itself. A newer one has the
// share in front of the colors.
bool Channels(View packed, std::size_t count, std::vector<Bytes>& channels, std::size_t pixels) {
    std::size_t at = 0;
    for (std::size_t i = 0; i < count; ++i) {
        Bytes& channel = channels.emplace_back();
        while (channel.size() < pixels) {
            if (at == packed.size()) return false;
            const std::size_t code = packed[at++], size = code & 0x80 ? code - 125 : code + 1;
            if (size > pixels - channel.size()) return false;
            if (code & 0x80) {
                if (at == packed.size()) return false;
                channel.insert(channel.end(), size, packed[at++]);
            } else {
                if (size > packed.size() - at) return false;
                channel.insert(channel.end(), packed.begin() + static_cast<std::ptrdiff_t>(at), packed.begin() + static_cast<std::ptrdiff_t>(at + size));
                at += size;
            }
        }
    }
    return true;
}

Picture Weighted(std::uint32_t side, View share, const Bytes& red, const Bytes& green, const Bytes& blue) {
    Picture picture{side, side, std::vector<std::uint32_t>(std::size_t{side} * side)};
    for (std::size_t i = 0; i < picture.pixels.size(); ++i) {
        const std::uint32_t a = share[i];
        const auto part = [&](std::uint32_t color) { return (color * a + 127) / 255; };
        picture.pixels[i] = a << 24 | part(red[i]) << 16 | part(green[i]) << 8 | part(blue[i]);
    }
    return picture;
}

std::optional<Picture> FromIcns(View file, std::uint32_t wanted, IWICImagingFactory& wic) {
    struct Size {
        std::uint32_t kind, side;
    };
    constexpr Size kSizes[]{{Kind("ic04"), 16},  {Kind("icp4"), 16},  {Kind("is32"), 16},  {Kind("ic05"), 32},  {Kind("icp5"), 32},  {Kind("ic11"), 32},
                            {Kind("il32"), 32},  {Kind("ih32"), 48},  {Kind("icp6"), 64},  {Kind("ic12"), 64},  {Kind("ic07"), 128}, {Kind("it32"), 128},
                            {Kind("ic08"), 256}, {Kind("ic13"), 256}, {Kind("ic09"), 512}, {Kind("ic14"), 512}, {Kind("ic10"), 1024}};
    constexpr std::pair<std::uint32_t, std::uint32_t> kShares[]{
        {Kind("is32"), Kind("s8mk")}, {Kind("il32"), Kind("l8mk")}, {Kind("ih32"), Kind("h8mk")}, {Kind("it32"), Kind("t8mk")}};
    std::map<std::uint32_t, View> parts;
    for (std::size_t at = 8; at + 8 <= file.size();) {
        const std::size_t size = Big<std::uint32_t>(file, at + 4);
        if (size < 8 || size > file.size() - at) break;
        parts.try_emplace(Big<std::uint32_t>(file, at), file.subspan(at + 8, size - 8));
        at += size;
    }
    const auto decode = [&](const Size& one) -> std::optional<Picture> {
        const auto part = parts.find(one.kind);
        if (part == parts.end()) return std::nullopt;
        const View data = part->second;
        const std::size_t pixels = std::size_t{one.side} * one.side;
        std::vector<Bytes> channels;
        if (data.size() > 4 && std::memcmp(data.data(), "ARGB", 4) == 0) {
            if (!Channels(data.subspan(4), 4, channels, pixels)) return std::nullopt;
            return Weighted(one.side, channels[0], channels[1], channels[2], channels[3]);
        }
        if (const auto share = std::ranges::find(kShares, one.kind, &std::pair<std::uint32_t, std::uint32_t>::first); share != std::end(kShares)) {
            const auto shares = parts.find(share->second);
            if (shares == parts.end() || shares->second.size() < pixels) return std::nullopt;
            const std::size_t skip = one.kind == Kind("it32") ? 4 : 0;
            return data.size() > skip && Channels(data.subspan(skip), 3, channels, pixels)
                       ? std::optional(Weighted(one.side, shares->second, channels[0], channels[1], channels[2]))
                       : std::nullopt;
        }
        return Decode(wic, data);  // PNG; the JPEG 2000 of icons from about 2008 is unknown to Windows, and another size takes its place
    };
    // The smallest one that is large enough, the margin counted; then the larger ones, then what is left.
    const auto enough = [&](const Size& one) { return one.side * 4 >= wanted * 5; };
    for (const Size& one : kSizes)
        if (enough(one))
            if (auto picture = decode(one)) return picture;
    for (std::size_t i = std::size(kSizes); i-- > 0;)
        if (!enough(kSizes[i]))
            if (auto picture = decode(kSizes[i])) return picture;
    return std::nullopt;
}

// --- Applications ---------------------------------------------------------------------------------------------------------------

// Which of the icon files is that of the application: the one that its list names, else the likely names, else the first.
std::string_view Choose(const std::vector<std::string>& files, std::string_view named, std::string_view app) {
    const auto find = [&](const std::string& wanted) {
        return std::ranges::find_if(files, [&](const std::string& file) { return file.size() == wanted.size() && EndsWith(file, wanted); });
    };
    for (const std::string& name : {std::string(named), std::string("AppIcon"), std::string(app), std::string("icon"), std::string("app")}) {
        if (name.empty()) continue;
        if (const auto found = find(EndsWith(name, ".icns") ? name : name + ".icns"); found != files.end()) return *found;
    }
    return files.empty() ? std::string_view() : std::string_view(files.front());
}

bool Removes(std::string_view app) { return app.contains("ninstall") || app.contains("Remove"); }

std::optional<Picture> OfPackage(const Shared& file, std::uint32_t size, IWICImagingFactory& wic);

// The files of a disk image, whichever file system it has.
struct Tree {
    struct Name {
        std::string name;
        bool folder;
    };
    std::function<std::vector<Name>(std::string_view folder)> list;
    std::function<Shared(std::string_view file)> open;  // nullptr: there is none, or it cannot be read
};

std::optional<Bytes> ReadAll(const Shared& file) {
    if (!file || !file->size() || file->size() > kMostPicture) return std::nullopt;
    Bytes bytes(static_cast<std::size_t>(file->size()));
    return file->Read(0, bytes) ? std::optional(std::move(bytes)) : std::nullopt;
}

std::optional<Picture> OfApplication(const Tree& tree, const std::string& app, std::uint32_t size, IWICImagingFactory& wic) {
    std::vector<std::string> icons;
    for (const Tree::Name& one : tree.list(app + std::string(kResources.substr(0, kResources.size() - 1))))
        if (!one.folder && EndsWith(one.name, ".icns")) icons.push_back(one.name);
    if (icons.empty()) return std::nullopt;
    const auto list = ReadAll(tree.open(app + std::string(kList)));
    const std::string named = list ? TextUnder(*list, "CFBundleIconFile") : std::string();
    const std::size_t slash = app.rfind('/') + 1;
    const std::string chosen(Choose(icons, named, std::string_view(app).substr(slash, app.size() - slash - 4)));
    const auto icon = ReadAll(tree.open(app + std::string(kResources) + chosen));
    return icon ? FromIcns(*icon, size, wic) : std::nullopt;
}

std::optional<Picture> OfTree(const Tree& tree, std::uint32_t size, IWICImagingFactory& wic) {
    std::vector<std::string> apps, folders, packages;
    const auto look = [&](const std::string& folder) {
        for (const Tree::Name& one : tree.list(folder)) {
            if (one.name.starts_with('.')) continue;
            std::string path = folder.empty() ? one.name : folder + '/' + one.name;
            if (one.folder && EndsWith(one.name, ".app")) apps.push_back(std::move(path));
            else if (one.folder && folder.empty()) folders.push_back(std::move(path));
            else if (!one.folder && (EndsWith(one.name, ".pkg") || EndsWith(one.name, ".mpkg"))) packages.push_back(std::move(path));
        }
    };
    look({});
    if (apps.empty() && packages.empty()) std::ranges::for_each(std::vector(folders), look);
    std::ranges::stable_sort(apps, {}, Removes);
    std::ranges::stable_sort(packages, {}, Removes);
    for (const std::string& app : apps)
        if (auto picture = OfApplication(tree, app, size, wic)) return picture;
    for (const std::string& package : packages)
        if (const Shared inside = tree.open(package))
            if (auto picture = OfPackage(inside, size, wic)) return picture;
    const auto own = ReadAll(tree.open(".VolumeIcon.icns"));
    return own ? FromIcns(*own, size, wic) : std::nullopt;
}

std::optional<Picture> OfDiskImage(const Shared& file, std::uint32_t size, IWICImagingFactory& wic) {
    const auto image = DiskImage::Open(file, {});
    if (!image) return std::nullopt;
    const Shared disk = *image;
    const auto pieces = [&](std::optional<std::vector<Piece>> places) {
        return places ? std::make_shared<ReadablePieces>(disk, std::move(*places)) : Shared();
    };
    for (const std::uint64_t at : (*image)->partitions())
        if (const auto volume = HfsVolume::Open(disk, at)) {
            const Tree tree{.list = [&](std::string_view folder) {
                                std::vector<Tree::Name> names;
                                for (auto& one : volume->List(folder)) names.push_back({std::move(one.name), one.folder});
                                return names;
                            },
                            .open = [&](std::string_view path) { return pieces(volume->Find(path)); }};
            return OfTree(tree, size, wic);
        }
    const auto container = AppleDisk::Open(disk, {});
    if (!container) return std::nullopt;
    for (const AppleDisk::Volume& volume : container->volumes()) {
        const Tree tree{.list = [&](std::string_view folder) {
                            std::vector<Tree::Name> names;
                            for (auto& one : container->List(volume, folder).value_or(std::vector<AppleDisk::Entry>()))
                                names.push_back({std::move(one.name), one.folder});
                            return names;
                        },
                        .open = [&](std::string_view path) { return pieces(container->Find(volume, path)); }};
        if (auto picture = OfTree(tree, size, wic)) return picture;
    }
    return std::nullopt;
}

// --- Installer packages ---------------------------------------------------------------------------------------------------------

// The files of a package pass by as a cpio archive of the oldest kind, and what belongs to the icon of its application stays here.
class Passing {
public:
    // False: enough has been seen, or this is no such archive.
    bool Take(View data) {
        const std::size_t whole = data.size();
        while (!data.empty()) {
            if (m_skip) {
                const std::size_t part = static_cast<std::size_t>(std::min<std::uint64_t>(m_skip, data.size()));
                if (m_keep) m_file.insert(m_file.end(), data.begin(), data.begin() + static_cast<std::ptrdiff_t>(part));
                m_skip -= part;
                data = data.subspan(part);
                if (!m_skip && m_keep) Keep();
                if (m_done) return false;
                continue;
            }
            const std::size_t wanted = m_name ? m_name : kHead, part = std::min(wanted - m_text.size(), data.size());
            m_text.append(reinterpret_cast<const char*>(data.data()), part);
            data = data.subspan(part);
            if (m_text.size() < wanted) break;
            if (!(m_name ? Begin() : Head())) {
                m_done = true;
                return false;
            }
        }
        return (m_seen += whole) < kMostPayload;
    }
    [[nodiscard]] std::uint64_t seen() const { return m_seen; }
    std::optional<Picture> Icon(std::uint32_t size, IWICImagingFactory& wic) const {
        for (const auto& [app, found] : m_apps) {
            if (found.icons.empty()) continue;
            std::vector<std::string> names;
            for (const auto& icon : found.icons) names.push_back(icon.first);
            const std::size_t slash = app.rfind('/') + 1;
            if (auto picture = FromIcns(
                    found.icons.at(std::string(Choose(names, found.named, std::string_view(app).substr(slash, app.size() - slash - 4)))), size, wic))
                return picture;
        }
        return std::nullopt;
    }

private:
    static constexpr std::size_t kHead = 76, kLongestName = 4096;
    struct Application {
        std::string named;  // the icon, by its list
        bool listed = false;
        std::map<std::string, Bytes> icons;
    };
    static bool Octal(std::string_view digits, std::uint64_t& value) {
        const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), value, 8);
        return error == std::errc{} && end == digits.data() + digits.size();
    }
    bool Head() {
        std::uint64_t name = 0;
        const std::string_view head(m_text);
        if (!head.starts_with("070707") || !Octal(head.substr(59, 6), name) || !Octal(head.substr(65, 11), m_size) || !name || name > kLongestName)
            return false;
        m_name = static_cast<std::size_t>(name);
        m_text.clear();
        return true;
    }
    bool Begin() {
        m_text.pop_back();  // the 0 behind it
        m_path = std::exchange(m_text, {});
        m_name = 0;
        if (m_path == "TRAILER!!!") return false;
        const std::size_t app = m_path.find(".app/");
        m_keep = false;
        if (app != m_path.npos && m_size && m_size <= kMostPicture) {
            const std::string_view inside = std::string_view(m_path).substr(app + 4);
            m_keep = inside == kList || (inside.starts_with(kResources) && EndsWith(inside, ".icns") && !inside.substr(kResources.size()).contains('/'));
        }
        m_app = m_keep ? m_path.substr(0, app + 4) : std::string();
        m_skip = m_size;
        return true;
    }
    void Keep() {
        Application& app = m_apps[m_app];
        Bytes file = std::exchange(m_file, {});
        m_keep = false;
        if (m_path.ends_with(kList)) {
            app.listed = true;
            app.named = TextUnder(file, "CFBundleIconFile");
        } else app.icons[m_path.substr(m_path.rfind('/') + 1)] = std::move(file);
        if (app.named.empty() || Removes(m_app)) return;
        const std::string wanted = EndsWith(app.named, ".icns") ? app.named : app.named + ".icns";
        m_done = app.icons.contains(wanted);
    }

    std::map<std::string, Application> m_apps;
    std::string m_text, m_path, m_app;
    std::size_t m_name = 0;            // the length of the name that comes next; 0: a head comes
    std::uint64_t m_size = 0, m_skip = 0, m_seen = 0;
    Bytes m_file;
    bool m_keep = false, m_done = false;
};

// xz blocks with their sizes in front, or gzip.
void Unpack(const Readable& file, const XarEntry& entry, Passing& passing) {
    std::uint8_t head[12];
    if (entry.length < sizeof head || !file.Read(entry.offset, head)) return;
    if (std::memcmp(head, "pbzx", 4) == 0) {
        const std::uint64_t end = entry.offset + entry.length;
        for (std::uint64_t at = entry.offset + sizeof head; at + 16 <= end;) {
            std::uint8_t sizes[16];
            if (!file.Read(at, sizes)) return;
            const std::uint64_t unpacked = Big<std::uint64_t>(sizes, 0), packed = Big<std::uint64_t>(sizes, 8);
            at += sizeof sizes;
            if (packed > end - at || packed > kMostPicture || unpacked > 2 * kMostPicture) return;
            Bytes block(static_cast<std::size_t>(packed)), plain;
            if (!file.Read(at, block)) return;
            at += packed;
            const bool isXz = block.size() >= 6 && std::memcmp(block.data(), "\xFD" "7zXZ", 6) == 0;
            if (isXz && !DecompressXz(block, plain, static_cast<std::size_t>(unpacked))) return;
            if (!passing.Take(isXz ? plain : block)) return;
        }
        return;
    }
    constexpr std::uint8_t kGzip[]{0x1F, 0x8B, 8, 0};  // without any of the fields that may stand in front
    if (std::memcmp(head, kGzip, sizeof kGzip) != 0) return;
    constexpr std::uint64_t kMostPacked = 256u << 20;
    Bytes packed(static_cast<std::size_t>(std::min(entry.length, kMostPacked)) - 10);
    if (file.Read(entry.offset + 10, packed)) (void)Inflate(packed, [&](View data) { return passing.Take(data); });
}

std::optional<Picture> OfPackage(const Shared& file, std::uint32_t size, IWICImagingFactory& wic) {
    auto entries = ReadXar(*file);
    if (!entries) return std::nullopt;
    std::erase_if(*entries, [](const XarEntry& entry) { return entry.name != L"Payload"; });
    std::ranges::stable_sort(*entries, std::greater(), &XarEntry::length);  // the application itself comes before what belongs to it
    std::uint64_t seen = 0;
    for (const XarEntry& entry : *entries) {
        Passing passing;
        Unpack(*file, entry, passing);
        if (auto picture = passing.Icon(size, wic)) return picture;
        if ((seen += passing.seen()) >= kMostPayloads) break;
    }
    return std::nullopt;
}

// --- Documents ------------------------------------------------------------------------------------------------------------------

// Pages, Numbers and Keynote write a ZIP archive with a picture of the first page.
std::optional<Picture> OfDocument(const Readable& file, IWICImagingFactory& wic) {
    constexpr std::size_t kTail = 22, kMostTail = kTail + 65535, kEntry = 46, kLocal = 30;
    Bytes tail(static_cast<std::size_t>(std::min<std::uint64_t>(file.size(), kMostTail)));
    if (tail.size() < kTail || !file.Read(file.size() - tail.size(), tail)) return std::nullopt;
    std::size_t end = tail.size() - kTail;
    while (Little<std::uint32_t>(tail, end) != 0x06054B50)
        if (!end--) return std::nullopt;
    const std::uint32_t length = Little<std::uint32_t>(tail, end + 12), place = Little<std::uint32_t>(tail, end + 16);
    if (length > kMostPicture) return std::nullopt;
    Bytes table(length);
    if (!file.Read(place, table)) return std::nullopt;
    for (const std::string_view wanted :
         {std::string_view("preview.jpg"), std::string_view("QuickLook/Thumbnail.jpg"), std::string_view("preview-web.jpg"),
          std::string_view("preview-micro.jpg")})
        for (std::size_t at = 0; at + kEntry <= table.size() && Little<std::uint32_t>(table, at) == 0x02014B50;) {
            const std::size_t name = Little<std::uint16_t>(table, at + 28),
                              next = at + kEntry + name + Little<std::uint16_t>(table, at + 30) + Little<std::uint16_t>(table, at + 32);
            if (next > table.size()) break;
            const std::string_view path(reinterpret_cast<const char*>(table.data()) + at + kEntry, name);
            if (path == wanted) {
                const std::uint16_t kind = Little<std::uint16_t>(table, at + 10);
                const std::uint32_t packed = Little<std::uint32_t>(table, at + 20), size = Little<std::uint32_t>(table, at + 24),
                                    head = Little<std::uint32_t>(table, at + 42);
                std::uint8_t local[kLocal];
                if (packed > kMostPicture || size > kMostPicture || !file.Read(head, local)) return std::nullopt;
                Bytes data(packed), plain;
                if (!file.Read(std::uint64_t{head} + kLocal + Little<std::uint16_t>(local, 26) + Little<std::uint16_t>(local, 28), data)) return std::nullopt;
                if (kind == 8) (void)Inflate(data, [&](View part) { plain.insert(plain.end(), part.begin(), part.end()); return plain.size() <= size; });
                if (auto picture = Decode(wic, kind == 8 ? plain : data)) return picture;
            }
            at = next;
        }
    return std::nullopt;
}

}  // namespace

std::optional<Picture> PictureOf(const Shared& file, std::uint32_t size, IWICImagingFactory& wic) {
    std::uint8_t head[4]{};
    if (!file || file->size() < 64 || !file->Read(0, head)) return std::nullopt;
    if (std::memcmp(head, "PK\3\4", 4) == 0) {
        const auto picture = OfDocument(*file, wic);
        return picture ? Scaled(wic, *picture, std::min(size, std::max(picture->width, picture->height))) : std::nullopt;
    }
    std::optional<Picture> icon;
    if (std::memcmp(head, "icns", 4) == 0) {
        const auto all = ReadAll(file);
        icon = all ? FromIcns(*all, size, wic) : std::nullopt;
    } else icon = std::memcmp(head, "xar!", 4) == 0 ? OfPackage(file, size, wic) : OfDiskImage(file, size, wic);
    return icon ? Scaled(wic, Trimmed(*icon), size) : std::nullopt;
}

}  // namespace WM::Image
