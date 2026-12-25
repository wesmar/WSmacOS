// WSmacOS © 2026 Marek Wesołowski - wesmar
// The parts of Apple's Mach-O format that a kernel collection and a kext for x86-64 are made of.
#pragma once
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <string_view>

namespace WM::Boot::MachO {

inline constexpr std::uint32_t kMagic = 0xFEEDFACF, kFatMagic = 0xBEBAFECA;  // the second is stored high byte first
inline constexpr std::uint32_t kX64 = 0x01000007;
inline constexpr std::uint32_t kKextFile = 11, kFileSet = 12;
inline constexpr std::uint32_t kNoUndefined = 0x1, kInCache = 0x80000000;  // flags of a header
inline constexpr std::uint32_t kPage = 4096;

struct Header { std::uint32_t magic, processor, subtype, type, commands, commandBytes, flags, reserved; };
struct FatHeader { std::uint32_t magic, count; };
struct FatPart { std::uint32_t processor, subtype, offset, bytes, align; };

enum : std::uint32_t {
    kSymbolTable = 0x2, kThread = 0x5, kDynamicSymbols = 0xB, kSegment = 0x19, kUuid = 0x1B, kMinimumVersion = 0x24,
    kSourceVersion = 0x2A, kBuildVersion = 0x32, kChainedFixups = 0x80000034, kFileSetEntry = 0x80000035,
};
struct Command { std::uint32_t type, bytes; };
struct Segment {
    std::uint32_t type, bytes;
    char name[16];
    std::uint64_t address, size, offset, fileSize;
    std::int32_t mostAccess, access;
    std::uint32_t sections, flags;
};
struct Section {
    char name[16], segment[16];
    std::uint64_t address, size;
    std::uint32_t offset, align, relocations, relocationCount, flags, reserved[3];
};
struct SymbolTable { std::uint32_t type, bytes, symbols, count, strings, stringBytes; };
struct DynamicSymbols {
    std::uint32_t type, bytes, firstLocal, locals, firstExternal, externals, firstUndefined, undefined;
    std::uint32_t contents[6], indirect, indirectCount, externalRelocations, externalRelocationCount, localRelocations, localRelocationCount;
};
struct LinkData { std::uint32_t type, bytes, offset, size; };
struct Thread { std::uint32_t type, bytes, kind, count; std::uint64_t registers[21]; };  // the state of a processor; 16 is rip
struct FileSetEntry { std::uint32_t type, bytes; std::uint64_t address, offset; std::uint32_t name, reserved; };

struct Symbol {
    std::uint32_t name;
    std::uint8_t type, section;
    std::uint16_t description;
    std::uint64_t value;
    [[nodiscard]] bool debug() const noexcept { return type & 0xE0; }
    [[nodiscard]] bool defined() const noexcept { return (type & 0x0E) == 0x02 || (type & 0x0E) == 0x0E; }  // absolute, or in a section
    [[nodiscard]] bool inSection() const noexcept { return (type & 0x0E) == 0x0E; }
    [[nodiscard]] bool weak() const noexcept { return description & 0xC0; }
};
struct Relocation {
    enum Kind : std::uint32_t { Pointer = 0, Branch = 2 };
    std::uint32_t address, info;
    [[nodiscard]] std::uint32_t target() const noexcept { return info & 0xFFFFFF; }  // a symbol, or a section
    [[nodiscard]] bool relative() const noexcept { return info >> 24 & 1; }
    [[nodiscard]] std::uint32_t length() const noexcept { return info >> 25 & 3; }  // as a power of two
    [[nodiscard]] bool external() const noexcept { return info >> 27 & 1; }
    [[nodiscard]] std::uint32_t kind() const noexcept { return info >> 28; }
};

// Pointers of a collection are links of a chain, one chain a page: the kernel follows it once when it
// starts and puts the address with the shift of this start in place of every link.
struct FixupHeader { std::uint32_t version, starts, imports, symbols, importCount, importFormat, symbolFormat; };
struct FixupSegment {  // followed by a std::uint16_t for each page: the first link, or kNoFixup
    std::uint32_t bytes;
    std::uint16_t pageSize, format;
    std::uint64_t offset;  // of the segment, from the header of the collection
    std::uint32_t mostValid;
    std::uint16_t pages;
};
inline constexpr std::uint32_t kFixupSegmentBytes = 22;  // without the padding of the compiler
inline constexpr std::uint16_t kNoFixup = 0xFFFF, kKernelCacheX64 = 11;
inline constexpr std::int32_t kWrite = 2;  // access to a segment
inline constexpr std::uint64_t kCollectionBase = 0xFFFFFF8000100000;  // the lowest address, what links count from

constexpr std::uint64_t MakeLink(std::uint64_t address, std::uint32_t next) noexcept {
    return ((address - kCollectionBase) & 0x3FFFFFFF) | static_cast<std::uint64_t>(next & 0xFFF) << 51;
}
constexpr std::uint64_t LinkTarget(std::uint64_t link) noexcept { return kCollectionBase + (link & 0x3FFFFFFF); }

struct Corrupt { std::wstring what; };  // thrown inside this folder only; the public functions turn it into a Result

// Bytes with a check on every access: the files come from outside.
template <class Byte>
class View {
public:
    View() = default;
    View(std::span<Byte> data) : m_data(data) {}
    template <class T>
    [[nodiscard]] T Get(std::uint64_t at) const {
        T value;
        std::memcpy(&value, Part(at, sizeof(T)).data(), sizeof(T));
        return value;
    }
    template <class T>
    void Put(std::uint64_t at, const T& value) const { std::memcpy(Part(at, sizeof(T)).data(), &value, sizeof(T)); }
    [[nodiscard]] std::span<Byte> Part(std::uint64_t at, std::uint64_t bytes) const {
        if (at > m_data.size() || bytes > m_data.size() - at) throw Corrupt{L"a part of the file lies past its end"};
        return m_data.subspan(static_cast<std::size_t>(at), static_cast<std::size_t>(bytes));
    }
    [[nodiscard]] std::string_view Text(std::uint64_t at) const {
        const std::span<Byte> rest = Part(at, m_data.size() - (at < m_data.size() ? at : m_data.size()));
        const void* end = rest.empty() ? nullptr : std::memchr(rest.data(), 0, rest.size());
        if (!end) throw Corrupt{L"a name in the file has no end"};
        const auto* first = reinterpret_cast<const char*>(rest.data());
        return {first, static_cast<const char*>(end)};
    }
    [[nodiscard]] std::size_t size() const noexcept { return m_data.size(); }

private:
    std::span<Byte> m_data;
};
using Reader = View<const std::uint8_t>;
using Writer = View<std::uint8_t>;

// Calls `visit(command, offset)` for every load command of the image at `start`.
template <class Byte, class Visit>
void EachCommand(const View<Byte>& file, std::uint64_t start, Visit&& visit) {
    const auto header = file.template Get<Header>(start);
    if (header.magic != kMagic || header.processor != kX64) throw Corrupt{L"it is not a program for x86-64"};
    std::uint64_t at = start + sizeof(Header);
    const std::uint64_t end = at + header.commandBytes;
    for (std::uint32_t i = 0; i < header.commands; ++i) {
        const auto command = file.template Get<Command>(at);
        if (command.bytes < sizeof(Command) || command.bytes > end - at) throw Corrupt{L"its load commands are damaged"};
        visit(command, at);
        at += command.bytes;
    }
}

template <std::size_t N>
std::string_view Name(const char (&field)[N]) noexcept { return {field, strnlen(field, N)}; }

constexpr std::uint64_t PageUp(std::uint64_t value) noexcept { return (value + kPage - 1) & ~std::uint64_t{kPage - 1}; }

}  // namespace WM::Boot::MachO
