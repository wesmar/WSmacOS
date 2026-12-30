// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "boot/KextLinker.h"
#include "support/Common.h"
#include <algorithm>
#include <format>
#include <set>

namespace WM::Boot {
namespace {

using namespace MachO;

constexpr std::string_view kSuperClass = "10superClassE", kMetaClassEnd = "10gMetaClassE", kMethod = "__ZN", kTable = "__ZTV";
constexpr std::string_view kMetaClass = "11OSMetaClass", kPureVirtual = "___cxa_pure_virtual", kPad = "_RESERVED";
constexpr std::string_view kUnresolved = "_gOSKextUnresolved";  // what a weak name gets that nobody has
constexpr std::uint32_t kTableStart = 16;                       // the first function: after the offset and the type
constexpr int kDeepest = 32;                                    // classes above each other

// kmod_info_64_v1 is packed, therefore offsets.
constexpr std::uint32_t kKmodAddress = 156, kKmodSize = 164, kKmodHeader = 172, kKmodBytes = 196;

Reader ForThisProcessor(Reader program) {
    if (program.Get<std::uint32_t>(0) != kFatMagic) return program;
    const auto big = [&](std::uint64_t at) { return _byteswap_ulong(program.Get<std::uint32_t>(at)); };
    for (std::uint32_t i = 0; i < std::min<std::uint32_t>(big(4), 16); ++i) {
        const std::uint64_t part = sizeof(FatHeader) + i * sizeof(FatPart);
        if (big(part) == kX64) return Reader{program.Part(big(part + offsetof(FatPart, offset)), big(part + offsetof(FatPart, bytes)))};
    }
    throw Corrupt{L"it has no part for x86-64"};
}

std::uint32_t Place(std::uint64_t value) {
    if (value > 0x3FFFFFFF) throw Corrupt{L"it is too large"};
    return static_cast<std::uint32_t>(value);
}

}  // namespace

std::string_view Module::NameOf(std::uint64_t address) const {
    for (const auto& [name, value] : m_names)
        if (value == address) return name;
    return {};
}

std::uint64_t Module::EndOf(std::uint64_t address) const {
    std::uint64_t end = ~std::uint64_t{0};
    for (const auto& [name, value] : m_names)
        if (value > address) end = std::min(end, value);
    return end;
}

LinkedKext::LinkedKext(Reader program, std::uint64_t address, std::uint32_t offset, const std::vector<const Module*>& needed)
    : m_address(address), m_offset(offset) {
    program = ForThisProcessor(program);
    LayOut(program);
    ReadSymbols(needed);
    TakeRelocations();
    for (const auto& [name, one] : m_classes) FunctionsOf(name, needed, 0);
    Bind();
    Finish();
}

std::uint32_t LinkedKext::SizeOf(Reader program) {
    program = ForThisProcessor(program);
    std::uint64_t end = 0;
    EachCommand(program, 0, [&](const Command& command, std::uint64_t at) {
        if (command.type != kSegment) return;
        const auto segment = program.Get<Segment>(at);
        end = std::max<std::uint64_t>(end, std::uint64_t{Place(segment.address)} + Place(segment.size));
    });
    return Place(PageUp(end));
}

// A kext on the disk leaves out what is zero; in a collection its file and its memory look the same.
void LinkedKext::LayOut(Reader program) {
    if (program.Get<Header>(0).type != kKextFile) throw Corrupt{L"it is not a kernel extension"};
    m_image.resize(SizeOf(program));
    const Writer image{m_image};
    EachCommand(program, 0, [&](const Command& command, std::uint64_t at) {
        switch (command.type) {
        case kSegment: {
            const auto segment = program.Get<Segment>(at);
            if (segment.fileSize > segment.size) throw Corrupt{L"a segment is larger in the file than in memory"};
            const auto from = program.Part(segment.offset, segment.fileSize);
            std::ranges::copy(from, image.Part(segment.address, segment.fileSize).begin());
            if (Name(segment.name) == "__LINKEDIT") m_linkData = at;
            break;
        }
        case kSymbolTable: m_symbolTable = at; break;
        case kDynamicSymbols: m_dynamicSymbols = at; break;
        case kUuid: case kMinimumVersion: case kSourceVersion: case kBuildVersion: break;
        default: throw Corrupt{std::format(L"it has a load command of an unknown kind ({:#x})", command.type)};
        }
    });
    if (!m_linkData || !m_symbolTable || !m_dynamicSymbols) throw Corrupt{L"it has no table of symbols"};
    if (image.Get<Header>(0).magic != kMagic) throw Corrupt{L"its first segment does not hold its header"};

    const auto table = program.Get<SymbolTable>(m_symbolTable);
    const auto strings = program.Part(table.strings, table.stringBytes);
    m_strings.assign(strings.begin(), strings.end());
    for (std::uint32_t i = 0; i < table.count; ++i) m_symbols.push_back(program.Get<Symbol>(table.symbols + std::uint64_t{i} * sizeof(Symbol)));

    const auto dynamic = program.Get<DynamicSymbols>(m_dynamicSymbols);
    const auto relocations = [&](std::uint32_t from, std::uint32_t count) {
        for (std::uint32_t i = 0; i < count; ++i) m_relocations.push_back(program.Get<Relocation>(from + std::uint64_t{i} * sizeof(Relocation)));
    };
    relocations(dynamic.externalRelocations, dynamic.externalRelocationCount);
    relocations(dynamic.localRelocations, dynamic.localRelocationCount);
}

void LinkedKext::ReadSymbols(const std::vector<const Module*>& needed) {
    const Reader strings{m_strings};
    for (const Symbol& symbol : m_symbols) {
        const std::string_view name = strings.Text(symbol.name);
        std::uint64_t target = 0;
        if (symbol.debug()) {
        } else if (symbol.defined()) {
            target = symbol.value + (symbol.inSection() ? m_address : 0);
            m_names.try_emplace(name, target);
            if (symbol.inSection() && name.starts_with(kMethod) && name.ends_with(kSuperClass)) {
                const std::string_view one = name.substr(kMethod.size(), name.size() - kMethod.size() - kSuperClass.size());
                m_classes.try_emplace(one, Place(symbol.value));
            }
        } else {
            for (const Module* module : needed)
                if ((target = module->Find(name)) != 0) break;
            if (!target && symbol.weak())
                for (const Module* module : needed)
                    if ((target = module->Find(kUnresolved)) != 0) break;
        }
        m_symbolNames.push_back(name);
        m_targets.push_back(target);
    }
    m_kmod = Find("_kmod_info");
    if (!m_kmod) throw Corrupt{L"it has no kmod_info"};
}

void LinkedKext::TakeRelocations() {
    const Writer image{m_image};
    for (const Relocation& one : m_relocations) {
        if (one.external() && one.target() >= m_symbols.size()) throw Corrupt{L"a relocation names a symbol that does not exist"};
        if (one.kind() == Relocation::Pointer && one.length() == 3 && !one.relative()) {
            if (one.external()) {
                m_external[one.address] = one.target();
            } else if (one.target() != 0) {  // 0: an absolute value, which stays
                m_pointers[one.address] = m_address + image.Get<std::uint64_t>(one.address);
                image.Put<std::uint64_t>(one.address, 0);
            }
        } else if (one.kind() == Relocation::Branch && one.length() == 2 && one.relative() && one.external()) {
            m_branches.push_back(one);
        } else {
            throw Corrupt{std::format(L"it has a relocation of an unknown kind ({:#x})", one.info >> 24)};
        }
    }
}

std::uint64_t LinkedKext::PointerAt(std::uint64_t address) const {
    if (address < m_address || address - m_address >= m_image.size()) return 0;
    const auto found = m_pointers.find(static_cast<std::uint32_t>(address - m_address));
    return found == m_pointers.end() ? 0 : found->second;
}

std::string_view LinkedKext::SuperName(std::uint32_t place) const {
    std::string_view name;
    if (const auto outside = m_external.find(place); outside != m_external.end()) name = m_symbolNames[outside->second];
    else if (const auto inside = m_pointers.find(place); inside != m_pointers.end()) name = NameOf(inside->second);
    if (!name.starts_with(kMethod) || !name.ends_with(kMetaClassEnd)) return {};
    return name.substr(kMethod.size(), name.size() - kMethod.size() - kMetaClassEnd.size());
}

// The functions of a class as they are called through its table. A class of this kext is completed on
// the way, after the class above it.
const LinkedKext::Table& LinkedKext::FunctionsOf(std::string_view name, const std::vector<const Module*>& needed, int depth) {
    if (const auto done = m_tables.find(name); done != m_tables.end()) return done->second;
    if (depth == kDeepest) throw Corrupt{L"its classes inherit from each other in a circle"};
    const std::string symbol = std::string{kTable}.append(name);
    if (const auto own = m_classes.find(name); own != m_classes.end()) {
        const std::string_view super = SuperName(own->second);
        const std::uint64_t table = Find(symbol), meta = Find(std::string{kTable}.append("N").append(name).append("9MetaClassE"));
        if (super.empty() || !table || !meta) throw Corrupt{std::format(L"its class {} is not complete", FromUtf8(name))};
        Inherit(meta, FunctionsOf(kMetaClass, needed, depth + 1), name, needed);
        return m_tables.emplace(name, Inherit(table, FunctionsOf(super, needed, depth + 1), name, needed)).first->second;
    }
    for (const Module* module : needed) {
        const std::uint64_t table = module->Find(symbol);
        if (!table) continue;
        Table functions;
        while (const std::uint64_t function = module->PointerAt(table + kTableStart + functions.size() * 8)) functions.push_back(function);
        return m_tables.emplace(name, std::move(functions)).first->second;
    }
    throw Corrupt{std::format(L"the class {} it inherits from is not there", FromUtf8(name))};
}

// A kext holds the tables of its classes as they were when it was compiled. The class above may since
// have put a function where a reserved slot was, or a class in between may have its own version of one:
// everything the kext does not define itself is taken from the class above as it is today.
LinkedKext::Table LinkedKext::Inherit(std::uint64_t own, const Table& above, std::string_view name, const std::vector<const Module*>& needed) {
    Table functions;
    for (std::uint32_t place = static_cast<std::uint32_t>(own - m_address) + kTableStart;; place += 8) {
        const std::size_t slot = functions.size();
        if (const auto inside = m_pointers.find(place); inside != m_pointers.end()) {
            functions.push_back(inside->second);
            continue;
        }
        const auto outside = m_external.find(place);
        if (outside == m_external.end()) return functions;
        std::uint64_t target = m_targets[outside->second];
        const std::string_view function = m_symbolNames[outside->second];
        if (slot < above.size() && !m_symbols[outside->second].defined() && function != kPureVirtual && target != above[slot]) {
            if (!target) {
                if (function.starts_with(std::string{kMethod}.append(name)) || function.starts_with(std::string{kMethod}.append("K").append(name)))
                    throw Corrupt{std::format(L"its class {} declares {} without having it", FromUtf8(name), FromUtf8(function))};
                for (const Module* module : needed)
                    if (module->NameOf(above[slot]).contains(kPad) && !function.contains(kPad))
                        throw Corrupt{std::format(L"it was made for a newer macOS: {} does not exist here", FromUtf8(function))};
            }
            target = above[slot];
            m_inherited[place] = target;
        }
        functions.push_back(target);
    }
}

void LinkedKext::Bind() {
    const Writer image{m_image};
    std::set<std::string_view> missing;
    for (const auto& [place, symbol] : m_external) {
        const auto inherited = m_inherited.find(place);
        const std::uint64_t target = inherited != m_inherited.end() ? inherited->second : m_targets[symbol];
        if (!target) missing.insert(m_symbolNames[symbol]);
        m_pointers[place] = target + image.Get<std::uint64_t>(place);
        image.Put<std::uint64_t>(place, 0);
    }
    for (const Relocation& branch : m_branches) {
        const std::uint64_t target = m_targets[branch.target()];
        if (!target) {
            missing.insert(m_symbolNames[branch.target()]);
            continue;
        }
        const std::int64_t distance = image.Get<std::int32_t>(branch.address) + static_cast<std::int64_t>(target - (m_address + branch.address + 4));
        if (distance != static_cast<std::int32_t>(distance)) throw Corrupt{L"it lies too far from the kernel"};
        image.Put(branch.address, static_cast<std::int32_t>(distance));
    }
    if (missing.empty()) return;
    std::wstring names;
    for (int shown = 0; const std::string_view name : missing) {
        if (shown++ == 5) break;
        names += (names.empty() ? L"" : L", ") + FromUtf8(name);
    }
    throw Corrupt{std::format(L"it needs {} functions this macOS does not have: {}", missing.size(), names)};
}

// The image becomes a part of a collection: no links left open, addresses of the kernel, offsets of the
// file of the collection, and a table of names (for reports of a panic) without the foreign ones.
void LinkedKext::Finish() {
    const Writer image{m_image};
    const auto link = image.Get<Segment>(m_linkData);
    std::ranges::fill(image.Part(link.address, m_image.size() - link.address), std::uint8_t{0});
    std::uint64_t at = link.address;
    std::uint32_t kept = 0;
    for (std::size_t i = 0; i < m_symbols.size(); ++i) {
        Symbol symbol = m_symbols[i];
        if (!symbol.debug() && !symbol.defined()) continue;
        if (symbol.inSection() && !symbol.debug()) symbol.value += m_address;
        image.Put(at, symbol);
        at += sizeof(Symbol);
        ++kept;
    }
    std::ranges::copy(m_strings, image.Part(at, m_strings.size()).begin());
    const std::uint32_t strings = m_offset + static_cast<std::uint32_t>(at);
    const std::uint64_t linkBytes = PageUp(at + m_strings.size() - link.address);

    std::uint64_t memory = 0;
    EachCommand(image, 0, [&](const Command& command, std::uint64_t place) {
        if (command.type != kSegment) return;
        auto segment = image.Get<Segment>(place);
        if (place == m_linkData) segment.size = linkBytes;
        memory += segment.size;
        segment.offset = m_offset + segment.address;
        segment.address += m_address;
        segment.fileSize = segment.size;
        segment.access = segment.mostAccess = Name(segment.name) == "__TEXT" ? 5 : 3;  // read and execute, or read and write
        image.Put(place, segment);
        for (std::uint32_t i = 0; i < segment.sections; ++i) {
            const std::uint64_t where = place + sizeof(Segment) + i * sizeof(Section);
            auto section = image.Get<Section>(where);
            section.offset = m_offset + Place(section.address);
            section.address += m_address;
            section.relocations = section.relocationCount = 0;
            image.Put(where, section);
        }
    });
    auto table = image.Get<SymbolTable>(m_symbolTable);
    table.symbols = m_offset + static_cast<std::uint32_t>(link.address);
    table.count = kept;
    table.strings = strings;
    image.Put(m_symbolTable, table);
    image.Put(m_dynamicSymbols, DynamicSymbols{.type = kDynamicSymbols, .bytes = sizeof(DynamicSymbols)});
    auto header = image.Get<Header>(0);
    header.flags = kNoUndefined | kInCache;
    image.Put(0, header);

    const std::uint64_t kmod = m_kmod - m_address;
    (void)image.Part(kmod, kKmodBytes);
    image.Put(kmod + kKmodAddress, m_address);
    image.Put(kmod + kKmodSize, memory);
    image.Put(kmod + kKmodHeader, std::uint64_t{0});  // with its real size the kernel would make the code unexecutable
}

}  // namespace WM::Boot
