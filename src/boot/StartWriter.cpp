// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "boot/StartWriter.h"
#include "boot/Collection.h"
#include "boot/MachO.h"
#include "boot/StartFile.h"
#include "support/Text.h"
#include <algorithm>
#include <array>
#include <string_view>

namespace WM::Boot {
namespace {

using namespace MachO;
using Bytes = std::vector<std::uint8_t>;

template <class T>
void Append(Bytes& to, const T& value) {
    const auto* first = reinterpret_cast<const std::uint8_t*>(&value);
    to.insert(to.end(), first, first + sizeof(T));
}

// The tree of devices that Apple's kernel gets from its boot loader: nodes with named values.
class Tree {
public:
    // A node with this many nodes in it; they have to follow. Values belong to the node opened last.
    void Node(std::string_view name, std::uint32_t nodes) {
        m_counted = m_tree.size();
        Append(m_tree, std::uint32_t{0});
        Append(m_tree, nodes);
        Text("name", name);
    }
    void Put(std::string_view name, std::span<const std::uint8_t> value) {
        char field[32]{};
        name.copy(field, sizeof(field) - 1);
        Append(m_tree, field);
        Append(m_tree, static_cast<std::uint32_t>(value.size()));
        m_tree.insert(m_tree.end(), value.begin(), value.end());
        m_tree.resize((m_tree.size() + 3) & ~std::size_t{3});
        ++reinterpret_cast<std::uint32_t&>(m_tree[m_counted]);
    }
    void Text(std::string_view name, std::string_view value) {
        const std::string text(value);  // the kernel wants the zero at its end
        Put(name, {reinterpret_cast<const std::uint8_t*>(text.c_str()), text.size() + 1});
    }
    void Wide(std::string_view name, std::string_view value) {
        Bytes text;
        for (const char c : value) Append(text, static_cast<char16_t>(c));
        Append(text, u'\0');
        Put(name, text);
    }
    template <class T>
    void Number(std::string_view name, T value) { Put(name, {reinterpret_cast<const std::uint8_t*>(&value), sizeof(value)}); }
    // An address, which the loader fills in, and a size.
    void Disk(std::string_view name, std::uint64_t bytes) {
        Number(name, std::array<std::uint64_t, 2>{0, bytes});
        m_values.push_back({static_cast<std::uint32_t>(m_tree.size() - 2 * sizeof(bytes)), Value::kDisk});
    }
    // The loader fills this one in.
    void Later(std::string_view name, Value::Kind kind) {
        const Bytes nothing(kind == Value::kRandom ? 64 : 8);
        Put(name, nothing);
        m_values.push_back({static_cast<std::uint32_t>(m_tree.size() - nothing.size()), kind});
    }

    [[nodiscard]] const Bytes& bytes() const noexcept { return m_tree; }
    [[nodiscard]] const std::vector<Value>& values() const noexcept { return m_values; }

private:
    Bytes m_tree;
    std::vector<Value> m_values;
    std::size_t m_counted = 0;
};

// A table of the firmware by its GUID, the way the kernel and its ACPI and SMBIOS drivers look for it.
void Table(Tree& tree, std::string_view guid, std::array<std::uint8_t, 16> raw, std::string_view alias, Value::Kind kind) {
    tree.Node(guid, 0);
    if (!alias.empty()) tree.Text("alias", alias);
    tree.Put("guid", raw);
    tree.Later("table", kind);
}

// SMBIOS stores the first three numbers of a UUID low byte first, macOS wants them as they are read.
std::array<std::uint8_t, 16> InTextOrder(std::span<const std::uint8_t, 16> uuid) {
    constexpr std::array<std::uint8_t, 16> kOrder{3, 2, 1, 0, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15};
    std::array<std::uint8_t, 16> read;
    std::ranges::transform(kOrder, read.begin(), [&](std::uint8_t from) { return uuid[from]; });
    return read;
}

Tree DescribeMachine(const StartSettings& settings) {
    constexpr std::uint64_t kBusFrequency = 200'000'000;  // of every virtual machine of Hyper-V
    Tree tree;
    tree.Node("/", 2);
    tree.Text("compatible", "ACPI");
    tree.Text("model", "ACPI");

    tree.Node("chosen", 1);
    tree.Text("boot-args", settings.commandLine);
    tree.Text("boot-uuid", settings.volume);
    if (settings.group) tree.Text("apfs-preboot-uuid", settings.volume);  // or the kernel would look for its system
    if (!settings.snapshot.empty()) tree.Text("root-snapshot-name", settings.snapshot);
    if (settings.diskBytes) {
        tree.Number("boot-ramdmg-size", settings.diskBytes);
        tree.Disk("boot-ramdmg-extents", settings.diskBytes);
    }
    tree.Text("booter-name", "WSBoot");
    tree.Text("boot-file", "boot\\System\\Library\\KernelCollections\\BootKernelExtensions.kc");
    tree.Number("machine-signature", std::uint32_t{0});
    tree.Later("random-seed", Value::kRandom);
    tree.Node("memory-map", 0);

    tree.Node("efi", 4);
    tree.Number("firmware-revision", std::uint32_t{0x100032});
    tree.Wide("firmware-vendor", "Microsoft");
    tree.Text("firmware-abi", "EFI64");
    tree.Node("kernel-compatibility", 0);
    tree.Number("x86_64", std::uint32_t{1});
    tree.Node("runtime-services", 0);
    tree.Later("table", Value::kRuntimeServices);
    tree.Node("configuration-table", 3);
    Table(
        tree, "8868E871-E4F1-11D3-BC22-0080C73C8881", {0x71, 0xE8, 0x68, 0x88, 0xF1, 0xE4, 0xD3, 0x11, 0xBC, 0x22, 0x00, 0x80, 0xC7, 0x3C, 0x88, 0x81},
        "ACPI_20", Value::kAcpi);
    Table(
        tree, "EB9D2D30-2D88-11D3-9A16-0090273FC14D", {0x30, 0x2D, 0x9D, 0xEB, 0x88, 0x2D, 0xD3, 0x11, 0x9A, 0x16, 0x00, 0x90, 0x27, 0x3F, 0xC1, 0x4D}, "ACPI",
        Value::kAcpi);
    Table(
        tree, "EB9D2D31-2D88-11D3-9A16-0090273FC14D", {0x31, 0x2D, 0x9D, 0xEB, 0x88, 0x2D, 0xD3, 0x11, 0x9A, 0x16, 0x00, 0x90, 0x27, 0x3F, 0xC1, 0x4D}, {},
        Value::kSmbios);
    tree.Node("platform", 0);
    tree.Number("FSBFrequency", kBusFrequency);
    tree.Number("InitialTSC", std::uint64_t{0});
    tree.Number("DevicePathsSupported", std::uint32_t{1});
    tree.Number("StartupPowerEvents", std::uint64_t{0});
    tree.Wide("SystemSerialNumber", settings.mac.serial);
    tree.Wide("Model", kModel);
    tree.Text("board-id", kBoard);
    tree.Put("system-id", InTextOrder(settings.mac.identity));
    return tree;
}

KernelArguments MakeArguments(const StartSettings& settings) {
    constexpr std::uint16_t kProtectionGiven = 1 << 3, kProtectionMayChange = 1 << 4, kBaseSystem = 1 << 5, kBlackBackground = 1 << 6;
    KernelArguments arguments{};
    if (settings.commandLine.size() >= sizeof(arguments.commandLine)) throw Corrupt{L"the command line of the kernel is too long"};
    arguments.revision = 1;
    arguments.version = 2;
    arguments.efiMode = 64;
    arguments.flags = kBlackBackground | (settings.base ? kProtectionGiven | kProtectionMayChange | kBaseSystem : kProtectionGiven);
    settings.commandLine.copy(arguments.commandLine, sizeof(arguments.commandLine) - 1);
    arguments.memorySize = settings.memory;
    arguments.protection = settings.protection;
    return arguments;
}

// What stands at the addresses of the collection, from the lowest one on.
Bytes MemoryOf(Reader file, const Collection& collection) {
    std::uint64_t first = ~std::uint64_t{0}, end = 0;
    for (const auto& [segment, at] : collection.segments()) {
        if (!segment.size) continue;
        first = std::min(first, segment.address);
        end = std::max(end, segment.address + segment.size);
    }
    constexpr std::uint64_t kMost = 0x20000000;
    if (first != kCollectionBase || end - first > kMost) throw Corrupt{L"its addresses are not the known ones"};
    Bytes memory(static_cast<std::size_t>(PageUp(end - first)));
    for (const auto& [segment, at] : collection.segments()) {
        if (segment.fileSize > segment.size) throw Corrupt{L"a segment has more data than memory"};
        std::ranges::copy(
            file.Part(segment.offset, segment.fileSize), memory.begin() + static_cast<std::ptrdiff_t>(segment.size ? segment.address - first : 0));
    }
    return memory;
}

struct Moving {
    std::vector<std::uint32_t> wide, narrow;  // addresses of 8 and of 4 bytes, by their place in the image
    std::uint32_t entry = 0;
};

// The kernel moves its kexts itself, but expects the loader to have moved the kernel.
Moving FindMoving(Reader file, const Collection& collection, std::size_t imageBytes) {
    const auto writable = std::ranges::find_if(collection.segments(), [](const Known& one) { return one.segment.access & kWrite; });
    if (writable == collection.segments().end()) throw Corrupt{L"it has nothing to write to"};
    const std::uint64_t base = writable->segment.address - kCollectionBase;  // the addresses of relocations count from it
    Moving moving;
    EachCommand(file, 0, [&](const Command& command, std::uint64_t at) {
        if (command.type == kThread) {
            constexpr std::size_t kInstruction = 16;
            moving.entry = static_cast<std::uint32_t>(file.Get<Thread>(at).registers[kInstruction] - kCollectionBase);
        }
        if (command.type != kDynamicSymbols) return;
        const auto symbols = file.Get<DynamicSymbols>(at);
        if (symbols.externalRelocationCount) throw Corrupt{L"its kernel needs symbols"};
        for (std::uint32_t i = 0; i < symbols.localRelocationCount; ++i) {
            const auto one = file.Get<Relocation>(symbols.localRelocations + std::uint64_t{i} * sizeof(Relocation));
            const std::uint64_t place = base + static_cast<std::int32_t>(one.address);  // some lie before it
            if (one.relative() || one.external() || one.kind() != Relocation::Pointer || one.length() < 2 || place > imageBytes - sizeof(std::uint64_t))
                throw Corrupt{L"its kernel has an unknown relocation"};
            (one.length() == 3 ? moving.wide : moving.narrow).push_back(static_cast<std::uint32_t>(place));
        }
    });
    if (moving.wide.empty() || moving.entry >= imageBytes) throw Corrupt{L"its kernel cannot be moved"};
    return moving;
}

// Hyper-V describes devices that Apple's drivers would take for something else.
constexpr Rename kRenames[]{
    {{'V', 'M', 'O', 'D'}, {'_', 'H', 'I', 'D'}, {'X', 'H', 'I', 'D'}},  // our kext looks for both by their name
    {{'V', 'M', 'B', 'S'}, {'_', 'H', 'I', 'D'}, {'X', 'H', 'I', 'D'}},
    {{'T', 'P', 'M', '2'}, {'_', 'S', 'T', 'A'}, {'X', 'S', 'T', 'A'}},  // SSDT-HV-DEV answers for the others
    {{'N', 'V', 'D', 'R'}, {'_', 'S', 'T', 'A'}, {'X', 'S', 'T', 'A'}},
    {{'E', 'P', 'C', '_'}, {'_', 'S', 'T', 'A'}, {'X', 'S', 'T', 'A'}},
    {{'B', 'A', 'T', '1'}, {'_', 'S', 'T', 'A'}, {'X', 'S', 'T', 'A'}},
};

// What Apple's drivers want to know from the firmware of a Mac. AppleImage4 checks the sealed parts of
// macOS as on a Mac without a security chip.
std::vector<Variable> DescribeFirmware(const StartSettings& settings) {
    using Group = std::array<std::uint8_t, 16>;
    static constexpr Group kApple{0x05, 0xDE, 0x1E, 0x4D, 0xC7, 0x38, 0x6A, 0x4A, 0x9C, 0xC6, 0x4B, 0xCC, 0xA8, 0xB3, 0x8C, 0x14};
    static constexpr Group kStart{0x10, 0x61, 0x43, 0x7C, 0x2A, 0xAB, 0xBB, 0x4B, 0xA8, 0x80, 0xFE, 0x41, 0x99, 0x5C, 0x9F, 0x82};
    static constexpr Group kSecureBoot{0x56, 0x35, 0xB7, 0x94, 0x97, 0x21, 0x02, 0x47, 0x82, 0xA8, 0x3E, 0x13, 0x37, 0xDA, 0xFB, 0xFB};
    std::vector<Variable> all;
    const auto put = [&](const Group& group, std::string_view name, std::span<const std::uint8_t> value) {
        Variable& one = all.emplace_back();
        if (name.size() >= sizeof(one.name) || value.size() > sizeof(one.value)) throw Corrupt{L"a value for the firmware is too long"};
        std::ranges::copy(group, one.group);
        std::ranges::copy(name, one.name);
        one.size = static_cast<std::uint32_t>(value.size());
        std::ranges::copy(value, one.value);
    };
    const auto number = [&]<class T>(const Group& group, std::string_view name, T value) {
        put(group, name, {reinterpret_cast<const std::uint8_t*>(&value), sizeof(value)});
    };
    const auto text = [&](const Group& group, std::string_view name, std::string_view value) {
        put(group, name, {reinterpret_cast<const std::uint8_t*>(value.data()), value.size()});
    };

    constexpr std::uint8_t kYes = 1, kNo = 0;
    number(kSecureBoot, "AppleSecureBootPolicy", kNo);
    number(kSecureBoot, "ApChipID", std::uint32_t{0x8012});
    number(kSecureBoot, "ApBoardID", std::uint32_t{0xF0});
    number(kSecureBoot, "ApSecurityDomain", std::uint32_t{1});
    number(kSecureBoot, "CertificateEpoch", std::uint8_t{2});
    for (const std::string_view name : {"ApProductionStatus", "ApSecurityMode", "EffectiveProductionStatus", "EffectiveSecurityMode", "InternalUseOnlyUnit"})
        number(kSecureBoot, name, kYes);
    number(kSecureBoot, "MixNMatchPreventionStatus", kNo);
    const auto identity = InTextOrder(settings.mac.identity);
    put(kSecureBoot, "ApECID", std::span(identity).first<8>());
    text(kSecureBoot, "HardwareModel", {"x86legacyap\0\0\0\0\0", 16});
    text(kSecureBoot, "CryptoDigestMethod", {"sha2-384\0\0\0\0\0\0\0\0", 16});

    number(kApple, "FirmwareFeatures", static_cast<std::uint32_t>(kFeatures));
    number(kApple, "FirmwareFeaturesMask", static_cast<std::uint32_t>(kKnownFeatures));
    number(kApple, "ExtendedFirmwareFeatures", kFeatures);
    number(kApple, "ExtendedFirmwareFeaturesMask", kKnownFeatures);
    text(kApple, "SSN", settings.mac.serial);
    text(kApple, "MLB", settings.mac.boardSerial);
    put(kApple, "ROM", settings.mac.network);
    if (settings.bluetooth) {
        // The Bluetooth of the Mac itself. Without a word about it macOS does not look for an adapter on USB.
        put(kStart, "bluetoothInternalControllerInfo", std::array<std::uint8_t, 14>{});
        all.back().kept = 1;
    }
    return all;
}

class FileWriter {
public:
    FileWriter() : m_file(StartFile::kSmallest) {}
    template <class T, std::size_t N>
    Part Add(std::span<T, N> data, std::size_t align = 16) {
        m_file.resize((m_file.size() + align - 1) & ~(align - 1));
        const Part part{static_cast<std::uint32_t>(m_file.size()), static_cast<std::uint32_t>(data.size_bytes())};
        const auto* first = reinterpret_cast<const std::uint8_t*>(data.data());
        m_file.insert(m_file.end(), first, first + data.size_bytes());
        return part;
    }
    Bytes m_file;
};

}  // namespace

Result<std::vector<std::uint8_t>> WriteStartFile(std::span<const std::uint8_t> raw, const StartSettings& settings) {
    try {
        const Reader file{raw};
        const Collection collection{file};
        const Bytes memory = MemoryOf(file, collection);
        const Moving moving = FindMoving(file, collection, memory.size());
        const Tree tree = DescribeMachine(settings);
        const KernelArguments arguments = MakeArguments(settings);
        const std::vector<Variable> variables = DescribeFirmware(settings);
        const Bytes smbios = DescribeMac(settings.mac, settings.memory, settings.processors);
        Bytes tables;
        for (const auto& table : settings.tables) tables.insert(tables.end(), table.begin(), table.end());

        FileWriter out;
        out.m_file.reserve(StartFile::kSmallest * 256 + memory.size());
        StartFile head{.mark = StartFile::kMark, .entry = moving.entry, .usual = settings.usual, .once = settings.once, .diskBytes = settings.diskBytes};
        std::ranges::copy(settings.diskPlace, head.diskPlace);
        head.addresses64 = out.Add(std::span(moving.wide));
        head.addresses32 = out.Add(std::span(moving.narrow));
        head.arguments = out.Add(std::span(&arguments, 1));
        head.tree = out.Add(std::span(tree.bytes()));
        head.values = out.Add(std::span(tree.values()));
        head.smbios = out.Add(std::span(smbios));
        head.tables = out.Add(std::span(tables));
        head.renames = out.Add(std::span(kRenames));
        head.variables = out.Add(std::span(variables));
        head.rootHash = out.Add(settings.rootHash);
        head.manifest = out.Add(settings.manifest);
        head.diskPieces = out.Add(std::span(settings.diskPieces));
        head.image = out.Add(std::span(memory), kPage);
        head.checksum = Checksum(out.m_file.data() + StartFile::kSmallest, head.image.offset - StartFile::kSmallest);
        head.imageCheck = Checksum(memory.data(), memory.size());
        std::memcpy(out.m_file.data(), &head, sizeof(head));
        return std::move(out.m_file);
    } catch (const Corrupt& corrupt) {
        return Fail(Text::Format(IDS_ERR_START_FILE, corrupt.what));
    }
}

}  // namespace WM::Boot
