// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "boot/KernelCollection.h"
#include "boot/Collection.h"
#include "boot/KextLinker.h"
#include "support/Text.h"
#include <algorithm>
#include <format>
#include <memory>
#include <optional>

namespace WM::Boot {
namespace {

using namespace MachO;

constexpr std::string_view kInterfaces = "com.apple.kpi.", kInfo = "__PRELINK_INFO";

// The little of XML that a list of properties of ours needs: values of the outermost dictionary.
std::string_view ValueOf(std::string_view list, std::string_view key) {
    const std::string wanted = std::format("<key>{}</key>", key);
    const std::size_t found = list.find(wanted);
    if (found == std::string_view::npos) return {};
    const std::size_t from = list.find('<', found + wanted.size());
    if (from == std::string_view::npos) return {};
    const std::size_t nameEnd = list.find_first_of(" />", from);
    if (nameEnd == std::string_view::npos) return {};
    const std::string end = std::format("</{}>", list.substr(from + 1, nameEnd - from - 1));
    const std::size_t inner = list.find('>', from), to = list.find(end, from);
    if (inner == std::string_view::npos || to == std::string_view::npos || to < inner) return {};
    return list.substr(inner + 1, to - inner - 1);
}

std::vector<const Module*> NeededBy(
    std::string_view information, Collection& collection, const std::map<std::string, std::unique_ptr<LinkedKext>, std::less<>>& added) {
    std::vector<const Module*> needed{collection.Find(kKernel)};
    std::string_view libraries = ValueOf(information, "OSBundleLibraries_x86_64");
    if (libraries.empty()) libraries = ValueOf(information, "OSBundleLibraries");
    constexpr std::string_view kOpen = "<key>";
    for (std::size_t at = libraries.find(kOpen); at != std::string_view::npos; at = libraries.find(kOpen, at)) {
        at += kOpen.size();
        const std::string_view id = libraries.substr(at, libraries.find('<', at) - at);
        if (id.starts_with(kInterfaces)) continue;  // names for parts of the kernel
        if (const auto ours = added.find(id); ours != added.end()) needed.push_back(ours->second.get());
        else if (const Module* module = collection.Find(id)) needed.push_back(module);
    }
    return needed;
}

std::string Describe(const Kext& kext, const LinkedKext& linked) {
    const std::size_t from = kext.information.find("<dict>"), to = kext.information.rfind("</dict>");
    if (from == std::string::npos || to == std::string::npos || to < from) throw Corrupt{L"its Info.plist is damaged"};
    std::string text = kext.information.substr(from, to - from);
    std::erase(text, '\r');  // the kernel does not know the line ends of Windows
    const auto number = [&](std::string_view key, std::uint64_t value) {
        std::format_to(std::back_inserter(text), "<key>{}</key><integer size=\"64\">{:#x}</integer>", key, value);
    };
    std::format_to(
        std::back_inserter(text),
        "<key>_PrelinkBundlePath</key><string>/Library/Extensions/{0}.kext</string><key>_PrelinkExecutableRelativePath</key><string>Contents/MacOS/{0}</string>",
        kext.name);
    number("_PrelinkExecutableSourceAddr", linked.address());
    number("_PrelinkExecutableLoadAddr", linked.address());
    number("_PrelinkExecutableSize", linked.image().size());
    number("_PrelinkKmodInfo", linked.kmod());
    return text + "</dict>\n";
}

// Where the list of all kexts ends in the description of a collection.
std::size_t EndOfList(std::string_view text) {
    std::size_t at = text.find("<key>_PrelinkInfoDictionary</key>");
    int depth = 0;
    while (at != std::string_view::npos) {
        const std::size_t open = text.find("<array>", at), close = text.find("</array>", at);
        if (close == std::string_view::npos) break;
        if (open < close) {
            ++depth;
            at = open + 1;
        } else {
            if (--depth == 0) return close;
            at = close + 1;
        }
    }
    throw Corrupt{L"its list of kexts has no end"};
}

// One chain for each page of the kexts, in the order of the addresses.
void WriteLinks(
    const Writer& out, const std::vector<const LinkedKext*>& kexts, std::uint64_t header, std::uint64_t table, std::uint32_t firstKext, std::uint32_t pages) {
    const FixupSegment head{
        .bytes = kFixupSegmentBytes + pages * 2,
        .pageSize = kPage,
        .format = kKernelCacheX64,
        .offset = kexts.front()->address() - header,
        .mostValid = 0,
        .pages = static_cast<std::uint16_t>(pages)};
    std::memcpy(out.Part(table, kFixupSegmentBytes).data(), &head, kFixupSegmentBytes);
    for (std::uint32_t page = 0; page < pages; ++page) out.Put(table + kFixupSegmentBytes + page * 2, kNoFixup);
    for (const LinkedKext* kext : kexts) {
        const std::uint32_t start = kext->offset() - firstKext;
        std::uint32_t page = ~0u;
        for (auto at = kext->pointers().begin(); at != kext->pointers().end(); ++at) {
            const auto after = std::next(at);
            const bool more = after != kext->pointers().end() && after->first / kPage == at->first / kPage;
            out.Put(kext->offset() + std::uint64_t{at->first}, MakeLink(at->second, more ? after->first - at->first : 0));
            if (at->first / kPage == page) continue;
            page = at->first / kPage;
            out.Put(table + kFixupSegmentBytes + std::uint64_t{start / kPage + page} * 2, static_cast<std::uint16_t>(at->first % kPage));
        }
    }
}

}  // namespace

Result<std::vector<std::uint8_t>> AddKexts(std::span<const std::uint8_t> original, std::span<const Kext> kexts) {
    const Kext* current = nullptr;
    try {
        Collection collection{Reader{original}};
        const Known link = collection.segment("__LINKEDIT"), info = collection.segment(kInfo), text = collection.segment("__TEXT");
        const std::uint64_t linkEnd = link.segment.address + link.segment.size;
        for (const Known& one : collection.segments())
            if (one.segment.address + one.segment.size > linkEnd) throw Corrupt{L"its last segment is not __LINKEDIT"};
        if (link.segment.offset + link.segment.fileSize != original.size() || link.segment.size != link.segment.fileSize || original.size() % kPage ||
            info.segment.sections != 1)
            throw Corrupt{L"its parts are not where they are expected"};

        // Apple's file as it is, the pages of our pointers, the kexts, the description of everything.
        std::uint32_t pages = 0;
        for (const Kext& kext : kexts) {
            current = &kext;
            pages += LinkedKext::SizeOf(Reader{kext.program}) / kPage;
        }
        current = nullptr;
        const std::uint64_t tableBytes = PageUp(kFixupSegmentBytes + std::uint64_t{pages} * 2);
        const std::uint64_t kextsBytes = std::uint64_t{pages} * kPage;
        const std::uint64_t firstKext = original.size() + tableBytes, firstAddress = linkEnd + tableBytes;
        const std::uint64_t infoOffset = firstKext + kextsBytes, infoAddress = firstAddress + kextsBytes;
        if (infoOffset > 0x3FFFFFFF || pages > 0xFFFF) throw Corrupt{L"it is too large"};

        std::map<std::string, std::unique_ptr<LinkedKext>, std::less<>> added;
        std::vector<const LinkedKext*> order;
        std::string list;
        std::vector<std::uint8_t> entries;
        std::uint64_t taken = 0;
        for (const Kext& kext : kexts) {
            current = &kext;
            const std::string id{ValueOf(kext.information, "CFBundleIdentifier")};
            if (id.empty()) throw Corrupt{L"its Info.plist has no identifier"};
            auto linked = std::make_unique<LinkedKext>(
                Reader{kext.program}, firstAddress + taken, static_cast<std::uint32_t>(firstKext + taken), NeededBy(kext.information, collection, added));
            taken += linked->image().size();
            list += Describe(kext, *linked);
            const std::size_t bytes = (sizeof(FileSetEntry) + id.size() + 8) & ~std::size_t{7}, at = entries.size();
            entries.resize(at + bytes);
            const Writer entry{std::span{entries}.subspan(at)};
            entry.Put(
                0, FileSetEntry{
                       .type = kFileSetEntry,
                       .bytes = static_cast<std::uint32_t>(bytes),
                       .address = linked->address(),
                       .offset = linked->offset(),
                       .name = sizeof(FileSetEntry)});
            std::memcpy(entry.Part(sizeof(FileSetEntry), id.size()).data(), id.data(), id.size());
            order.push_back(linked.get());
            if (!added.emplace(id, std::move(linked)).second) throw Corrupt{L"it is there twice"};
        }
        current = nullptr;

        const auto old = Reader{original}.Text(info.segment.offset);
        const std::size_t end = EndOfList(old);
        const std::uint64_t infoBytes = PageUp(old.size() + list.size() + 1);
        std::vector<std::uint8_t> result(static_cast<std::size_t>(infoOffset + infoBytes));
        const Writer out{result};
        std::ranges::copy(original, result.begin());
        for (const LinkedKext* kext : order) std::ranges::copy(kext->image(), out.Part(kext->offset(), kext->image().size()).begin());
        auto write = out.Part(infoOffset, infoBytes).begin();
        for (const std::string_view part : {old.substr(0, end), std::string_view{list}, old.substr(end)}) write = std::ranges::copy(part, write).out;

        // The table of pointers has places for more segments than it uses; one of them becomes ours.
        const auto fixups = out.Get<FixupHeader>(collection.fixups().offset);
        const std::uint64_t starts = std::uint64_t{collection.fixups().offset} + fixups.starts;
        std::optional<std::uint64_t> place;
        for (std::uint32_t i = 0, count = out.Get<std::uint32_t>(starts); i < count && !place; ++i)
            if (const std::uint64_t at = starts + 4 + std::uint64_t{i} * 4; out.Get<std::uint32_t>(at) == 0) place = at;
        if (!place) throw Corrupt{L"its table of pointers is full"};
        out.Put(*place, static_cast<std::uint32_t>(original.size() - starts));
        WriteLinks(out, order, text.segment.address, original.size(), static_cast<std::uint32_t>(firstKext), pages);

        // The commands: the kexts, one segment over all of them, and the description at its new place. The old
        // description keeps its segment under another name, because its address counts for other segments.
        auto header = out.Get<Header>(0);
        std::uint64_t at = sizeof(Header) + header.commandBytes;
        if (at + entries.size() + sizeof(Segment) * 2 + sizeof(Section) > text.segment.fileSize) throw Corrupt{L"its header has no room for more kexts"};
        const auto append = [&](std::span<const std::uint8_t> bytes, std::uint32_t commands) {
            std::ranges::copy(bytes, out.Part(at, bytes.size()).begin());
            at += bytes.size();
            header.commands += commands;
        };
        const auto bytesOf = []<class T>(const T& value) { return std::span{reinterpret_cast<const std::uint8_t*>(&value), sizeof(T)}; };
        append(entries, static_cast<std::uint32_t>(order.size()));
        Segment ours{
            .type = kSegment,
            .bytes = sizeof(Segment),
            .address = firstAddress,
            .size = kextsBytes,
            .offset = firstKext,
            .fileSize = kextsBytes,
            .mostAccess = 7,
            .access = 7};
        std::ranges::copy(std::string_view{"__WSMACOS"}, ours.name);
        append(bytesOf(ours), 1);
        const auto move = [&](Segment segment, Section section) {
            segment.address = section.address = infoAddress;
            segment.offset = infoOffset;
            segment.size = segment.fileSize = section.size = infoBytes;
            section.offset = static_cast<std::uint32_t>(infoOffset);
            return std::pair{segment, section};
        };
        auto section = out.Get<Section>(info.at + sizeof(Segment));
        const auto moved = move(info.segment, section);
        append(bytesOf(moved.first), 1);
        append(bytesOf(moved.second), 0);
        Segment before = info.segment;
        std::memset(before.name, 0, sizeof(before.name));
        std::ranges::copy(std::string_view{"__OLD_INFO"}, before.name);
        std::memcpy(section.segment, before.name, sizeof(before.name));
        std::memcpy(section.name, before.name, sizeof(before.name));
        out.Put(info.at, before);
        out.Put(info.at + sizeof(Segment), section);
        header.commandBytes = static_cast<std::uint32_t>(at - sizeof(Header));
        out.Put(0, header);

        Segment longer = link.segment;
        longer.size += tableBytes;
        longer.fileSize += tableBytes;
        out.Put(link.at, longer);
        EachCommand(out, collection.kernel(), [&](const Command& command, std::uint64_t where) {  // the kernel knows the place too
            if (command.type != kSegment) return;
            const auto segment = out.Get<Segment>(where);
            if (Name(segment.name) != kInfo || segment.sections != 1) return;
            const auto inner = move(segment, out.Get<Section>(where + sizeof(Segment)));
            out.Put(where, inner.first);
            out.Put(where + sizeof(Segment), inner.second);
        });
        return result;
    } catch (const Corrupt& corrupt) {
        return Fail(current ? Text::Format(IDS_ERR_KEXT, FromUtf8(current->name), corrupt.what) : Text::Format(IDS_ERR_COLLECTION, corrupt.what));
    }
}

}  // namespace WM::Boot
