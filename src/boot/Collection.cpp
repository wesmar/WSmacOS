// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "boot/Collection.h"
#include "support/Common.h"
#include <format>

namespace WM::Boot {
namespace {

using namespace MachO;

constexpr std::uint64_t kKernelAddresses = 0xFFFFFF8000000000;

// An image inside Apple's collection.
class Resident final : public Module {
public:
    Resident(Reader file, std::span<const Known> segments, std::uint64_t offset) : m_file(file), m_segments(segments) {
        std::uint64_t at = 0;
        EachCommand(file, offset, [&](const Command& command, std::uint64_t where) { if (command.type == kSymbolTable) at = where; });
        if (!at) return;
        const auto table = file.Get<SymbolTable>(at);
        const Reader strings{file.Part(table.strings, table.stringBytes)};
        m_names.reserve(table.count);
        for (std::uint32_t i = 0; i < table.count; ++i) {
            const auto symbol = file.Get<Symbol>(table.symbols + std::uint64_t{i} * sizeof(Symbol));
            if (!symbol.debug() && symbol.defined()) m_names.try_emplace(strings.Text(symbol.name), symbol.value);
        }
    }
    [[nodiscard]] std::uint64_t PointerAt(std::uint64_t address) const override {
        const auto link = m_file.Get<std::uint64_t>(OffsetOf(m_segments, address));
        return link == 0 || link >= kKernelAddresses ? link : LinkTarget(link);
    }

private:
    Reader m_file;
    std::span<const Known> m_segments;
};

}  // namespace

std::uint64_t OffsetOf(std::span<const Known> segments, std::uint64_t address) {
    for (const auto& [segment, at] : segments)
        if (address >= segment.address && address - segment.address < segment.fileSize) return segment.offset + (address - segment.address);
    throw Corrupt{L"an address points outside of it"};
}

Collection::Collection(Reader file) : m_file(file) {
    if (file.Get<Header>(0).type != kFileSet) throw Corrupt{L"it is not a kernel collection"};
    EachCommand(file, 0, [&](const Command& command, std::uint64_t at) {
        if (command.type == kSegment) m_segments.push_back({file.Get<Segment>(at), at});
        if (command.type == kChainedFixups) m_fixups = file.Get<LinkData>(at);
        if (command.type == kFileSetEntry) {
            const auto entry = file.Get<FileSetEntry>(at);
            m_entries.emplace(file.Text(at + entry.name), entry.offset);
        }
    });
    if (!m_fixups.size) throw Corrupt{L"it has no table of pointers"};
    if (!m_entries.contains(kKernel)) throw Corrupt{L"it holds no kernel"};
}

const Module* Collection::Find(std::string_view id) {
    if (const auto known = m_modules.find(id); known != m_modules.end()) return known->second.get();
    const auto entry = m_entries.find(id);
    if (entry == m_entries.end()) return nullptr;
    return m_modules.emplace(id, std::make_unique<Resident>(m_file, m_segments, entry->second)).first->second.get();
}

const Known& Collection::segment(std::string_view name) const {
    for (const Known& one : m_segments)
        if (Name(one.segment.name) == name) return one;
    throw Corrupt{std::format(L"it has no segment {}", FromUtf8(name))};
}

}  // namespace WM::Boot
