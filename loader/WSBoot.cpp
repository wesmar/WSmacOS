// WSmacOS © 2026 Marek Wesołowski - wesmar
// WSBoot.efi: starts macOS in a virtual machine of Hyper-V from the file that WSmacOS.exe prepared for
// it (src/boot/StartFile.h), without Apple's boot.efi. Everything that needs a decision is done on
// Windows. What goes wrong here, or what macOS wants instead, WSmacOS.exe reads in a report on the boot
// disk; after the point of no return nothing can fail any more that was not checked before.
#include "Firmware.h"
#include "Tables.h"
#include "Variables.h"
#include "boot/StartFile.h"

extern "C" [[noreturn]] void EnterKernel(UINT64 entry, UINT64 arguments, UINT64 pageTables, UINT64 page);
extern "C" const UINT8 kCrossing[], kCrossingEnd[];  // the part of EnterKernel that runs from a page below 1 GB

namespace WM::Boot {
namespace {

constexpr UINT64 kMegabyte = 1 << 20, kGigabyte = 1 << 30;
constexpr UINT64 kKernelAddresses = 0xFFFFFF8000000000;  // the kernel sees the first gigabyte of memory here

// One block of memory below 1 GB, given away piece by piece. The kernel lies at its start and takes all
// of the block for its own.
struct Block {
    UINT64 next, end;
    [[nodiscard]] UINT64 Take(UINT64 bytes) {
        const UINT64 start = next;
        next += PageUp(bytes);
        return next <= end ? start : 0;
    }
};

struct MemoryMap {
    EFI_MEMORY_DESCRIPTOR* first;
    UINTN space, bytes, key, stride;
    UINT32 version;

    [[nodiscard]] bool Read() {
        bytes = space;
        return !EFI_ERROR(Services().GetMemoryMap(&bytes, first, &key, &stride, &version));
    }
    template <class Visit>
    void Each(Visit&& visit) const {
        for (UINTN at = 0; at + stride <= bytes; at += stride) visit(*reinterpret_cast<EFI_MEMORY_DESCRIPTOR*>(reinterpret_cast<UINT8*>(first) + at));
    }
    [[nodiscard]] UINT64 RuntimePages() const {
        UINT64 pages = 0;
        Each([&](const EFI_MEMORY_DESCRIPTOR& one) { if (one.Attribute & EFI_MEMORY_RUNTIME) pages += one.NumberOfPages; });
        return pages;
    }
};

UINT64 Random() {
    UINT64 value = 0;
    for (int i = 0; i < 100; ++i)
        if (_rdrand64_step(&value)) return value;
    return __rdtsc() * 0x9E3779B97F4A7C15;
}

// The kernel starts at a different address every time, in steps of 2 MB. 0: no room.
UINT64 ChoosePlace(const MemoryMap& map, UINT64 bytes) {
    constexpr UINT64 kStep = 2 * kMegabyte, kAfter = 64 * kMegabyte;  // the kernel's first page tables come behind the block
    const auto places = [&](UINT64 wanted) {
        UINT64 found = 0, place = 0;
        map.Each([&](const EFI_MEMORY_DESCRIPTOR& one) {
            if (one.Type != EfiConventionalMemory) return;
            const UINT64 end = Smaller(one.PhysicalStart + one.NumberOfPages * kPage, kGigabyte);
            for (UINT64 at = StartFile::kFirstAddress; at + bytes + kAfter <= end; at += kStep)
                if (at >= one.PhysicalStart && found++ == wanted) place = at;
        });
        return wanted == ~0ull ? found : place;
    };
    const UINT64 count = places(~0ull);
    return count ? places(Random() % count) : 0;
}

// Pages that map memory 1:1, for the way from the firmware's 64-bit world into the kernel's 32-bit one:
// the first 4 GB and the gigabyte with this program. The firmware's own do not let us run code there.
UINT64 MapMemory(UINT64 tables, UINT64 program) {
    constexpr UINT64 kUse = 3, kLarge = 0x80;  // present and writable; 2 MB
    auto* const table = reinterpret_cast<UINT64*>(tables);
    __stosq(table, 0, 7 * 512);
    UINT64 *const top = table, *const low = table + 512, *const high = table + 1024;
    const auto fill = [&](UINT64* directory, UINT64 gigabyte) {
        for (UINT64 i = 0; i < 512; ++i) directory[i] = (gigabyte * kGigabyte + i * 2 * kMegabyte) | kUse | kLarge;
        return reinterpret_cast<UINT64>(directory) | kUse;
    };
    top[0] = reinterpret_cast<UINT64>(low) | kUse;
    for (UINT64 i = 0; i < 3; ++i) low[i] = fill(table + (3 + i) * 512, i);
    const UINT64 mine = program / kGigabyte;
    if (mine >= 3) {
        UINT64* directories = low;
        if (mine >= 512) {
            directories = high;
            top[mine / 512] = reinterpret_cast<UINT64>(high) | kUse;
        }
        directories[mine % 512] = fill(table + 6 * 512, mine);
    }
    return tables;
}
constexpr UINT64 kMapBytes = 7 * kPage;

void SetScreen(KernelArguments& arguments) {
    EFI_GRAPHICS_OUTPUT_PROTOCOL* output = nullptr;
    if (EFI_ERROR(Services().LocateProtocol(&kGraphics, nullptr, reinterpret_cast<void**>(&output))) || !output->Mode || !output->Mode->Info) return;
    const auto& mode = *output->Mode->Info;
    if (mode.PixelFormat != PixelBlueGreenRedReserved8BitPerColor) return;
    constexpr UINT32 kPicture = 1;
    arguments.screen = {.display = kPicture, .rowBytes = mode.PixelsPerScanLine * 4, .width = mode.HorizontalResolution, .height = mode.VerticalResolution,
                        .depth = 32, .address = output->Mode->FrameBufferBase};
    if (output->Mode->FrameBufferBase >> 32) return;
    const UINT32 old[]{static_cast<UINT32>(arguments.screen.address), kPicture, arguments.screen.rowBytes, mode.HorizontalResolution, mode.VerticalResolution, 32};
    __movsb(reinterpret_cast<UINT8*>(arguments.oldScreen), reinterpret_cast<const UINT8*>(old), sizeof(old));
}

struct Start {
    StartFile head;
    UINT8* parts;  // the file from kSmallest to the image

    template <class T>
    [[nodiscard]] T* Get(Part part) const { return reinterpret_cast<T*>(parts + part.offset - StartFile::kSmallest); }
    [[nodiscard]] bool Inside(Part part) const {
        return part.offset >= StartFile::kSmallest && part.offset <= head.image.offset && part.size <= head.image.offset - part.offset;
    }
    [[nodiscard]] const char* Open(File& file) {
        if (!file.Read(0, &head, sizeof(head)) || head.mark != StartFile::kMark) return "its start file is damaged";
        if (head.image.offset < StartFile::kSmallest || head.image.offset > 64 * kMegabyte || head.image.size > kGigabyte / 2) return "its start file is damaged";
        const UINT64 bytes = head.image.offset - StartFile::kSmallest;
        parts = static_cast<UINT8*>(Allocate(bytes));
        if (!parts || !file.Read(StartFile::kSmallest, parts, bytes)) return "its start file cannot be read";
        if (Checksum(parts, bytes) != head.checksum) return "its start file is damaged";
        const Part all[]{head.addresses64, head.addresses32, head.arguments, head.tree, head.values, head.smbios, head.tables, head.renames, head.variables, head.rootHash, head.manifest, head.diskPieces};
        for (const Part& part : all)
            if (!Inside(part)) return "its start file is damaged";
        return head.arguments.size == sizeof(KernelArguments) ? nullptr : "its start file is of another version";
    }
};

// The image of a disk, in memory that the kernel leaves alone.
const char* LoadDisk(const Start& start, EFI_HANDLE volume, UINT64& place) {
    const StartFile& head = start.head;
    if (!head.diskBytes) return nullptr;
    EFI_PHYSICAL_ADDRESS memory = 0;
    if (EFI_ERROR(Services().AllocatePages(AllocateAnyPages, EfiACPIMemoryNVS, PageUp(head.diskBytes) / kPage, &memory))) return "there is not enough memory for the disk that macOS starts from";
    place = memory;
    const UINT64 before = Milliseconds();
    if (!head.diskPieces.size) {
        File file;
        if (!file.Open(volume, L"\\EFI\\WSBoot\\disk.dmg") || !file.Read(0, reinterpret_cast<void*>(memory), head.diskBytes)) return "the disk that macOS starts from cannot be read";
    } else {
        Disk disk;
        if (!disk.Open(head.diskPlace)) return "the disk of macOS is not there";
        const auto* const pieces = start.Get<const DiskPiece>(head.diskPieces);
        UINT64 left = head.diskBytes;
        for (UINT32 i = 0; i < head.diskPieces.size / sizeof(DiskPiece); ++i) {
            if (pieces[i].bytes > left || !disk.Read(pieces[i].at, reinterpret_cast<void*>(memory), pieces[i].bytes)) return "the disk of macOS cannot be read";
            memory += pieces[i].bytes;
            left -= pieces[i].bytes;
        }
        if (left) return "its start file is damaged";
    }
    Note("milliseconds to read the disk: ", Milliseconds() - before);
    return nullptr;
}

// Everything up to the jump. Comes back only with the reason why macOS cannot be started, or when macOS wants another
// start.
const char* StartKernel(EFI_HANDLE self, const EFI_LOADED_IMAGE_PROTOCOL& program, File& file, Report& report) {
    if (__readcr4() & (1 << 12)) return "the firmware uses pages of five levels";  // MapMemory() makes four
    Start start{};
    if (const char* problem = start.Open(file)) return problem;
    const StartFile& head = start.head;
    if (OtherStartWanted(head, report)) return "macOS wants another start";
    UINT64 disk = 0;
    if (const char* problem = LoadDisk(start, program.DeviceHandle, disk)) return problem;

    MemoryMap map{.space = 64 * 1024};
    map.first = static_cast<EFI_MEMORY_DESCRIPTOR*>(Allocate(map.space));
    if (!map.first || !map.Read()) return "the firmware does not describe its memory";
    constexpr UINT64 kSparePages = 256;  // the firmware may take some more until the end
    const UINT64 runtimePages = map.RuntimePages() + kSparePages;
    const UINT64 bytes = PageUp(head.image.size) + PageUp(head.tree.size) + PageUp(head.smbios.size) + PageUp(head.rootHash.size) + PageUp(head.manifest.size) + map.space + (runtimePages + 8) * kPage + kMapBytes;
    const UINT64 kernel = ChoosePlace(map, bytes);
    EFI_PHYSICAL_ADDRESS place = kernel;
    if (!kernel || EFI_ERROR(Services().AllocatePages(AllocateAddress, EfiLoaderData, bytes / kPage, &place))) return "there is no room for the kernel";
    Block block{kernel, kernel + bytes};
    const UINT64 slide = kernel - StartFile::kFirstAddress;

    const UINT64 image = block.Take(head.image.size), before = Milliseconds();
    if (!file.Read(head.image.offset, reinterpret_cast<void*>(image), head.image.size)) return "the kernel cannot be read";
    if (Checksum(reinterpret_cast<const void*>(image), head.image.size) != head.imageCheck) return "the kernel is damaged";
    Note("milliseconds to read the kernel: ", Milliseconds() - before);
    const auto move = [&]<class T>(Part list, T by) {
        const auto* const places = start.Get<const UINT32>(list);
        for (UINT32 i = 0; i < list.size / sizeof(UINT32); ++i) *reinterpret_cast<T*>(image + places[i]) += by;
    };
    move(head.addresses64, slide);
    move(head.addresses32, static_cast<UINT32>(slide));

    const UINT64 acpi = PrepareAcpi(start.Get<UINT8>(head.tables), head.tables.size, start.Get<const Rename>(head.renames), head.renames.size / sizeof(Rename));
    if (!acpi) return "the firmware's ACPI tables are not the known ones";
    const UINT64 smbios = block.Take(head.smbios.size + kPage), smbiosEntry = PageUp(smbios + head.smbios.size);
    WriteSmbios(start.Get<const UINT8>(head.smbios), head.smbios.size, smbios, smbiosEntry);

    const auto copy = [&](Part part) {
        const UINT64 to = block.Take(part.size);
        __movsb(reinterpret_cast<UINT8*>(to), start.Get<const UINT8>(part), part.size);
        return to;
    };
    const UINT64 rootHash = copy(head.rootHash), manifest = copy(head.manifest), tree = copy(head.tree);
    const auto* const values = start.Get<const Value>(head.values);
    for (UINT32 i = 0; i < head.values.size / sizeof(Value); ++i) {
        auto* const at = reinterpret_cast<UINT64*>(tree + values[i].offset);
        switch (values[i].kind) {
        case Value::kRandom: for (int k = 0; k < 8; ++k) at[k] = Random(); break;
        case Value::kRuntimeServices: *at = reinterpret_cast<UINT64>(System().RuntimeServices); break;
        case Value::kAcpi: *at = acpi; break;
        case Value::kSmbios: *at = smbiosEntry; break;
        case Value::kDisk: *at = disk; break;
        }
    }

    auto& arguments = *reinterpret_cast<KernelArguments*>(copy(head.arguments));
    ReadPreferences(arguments);
    SetScreen(arguments);
    auto& system = *reinterpret_cast<EFI_SYSTEM_TABLE*>(block.Take(kPage));
    auto* const tables = reinterpret_cast<EFI_CONFIGURATION_TABLE*>(block.Take(kPage));
    tables[0] = {kAcpi2, reinterpret_cast<void*>(acpi)};
    tables[1] = {kAcpi1, reinterpret_cast<void*>(acpi)};
    tables[2] = {kSmbiosTable, reinterpret_cast<void*>(smbiosEntry)};
    const UINT64 crossing = block.Take(kPage), pageTables = MapMemory(block.Take(kMapBytes), reinterpret_cast<UINT64>(program.ImageBase));
    __movsb(reinterpret_cast<UINT8*>(crossing), kCrossing, static_cast<size_t>(kCrossingEnd - kCrossing));
    map.first = reinterpret_cast<EFI_MEMORY_DESCRIPTOR*>(block.Take(map.space));
    const UINT64 runtime = block.Take(runtimePages * kPage);  // only its addresses are used
    if (!runtime) return "there is no room for the tables";

    SetVariables(start.Get<const Variable>(head.variables), head.variables.size / sizeof(Variable));
    Note("milliseconds until the kernel starts: ", Milliseconds());
    do {
        if (!map.Read()) return "the firmware does not describe its memory";
        if (map.RuntimePages() > runtimePages) return "the firmware took too much memory";
    } while (EFI_ERROR(Services().ExitBootServices(self, map.key)));

    // From here on there is no way back and no firmware but its runtime services.
    _disable();
    UINT64 address = kKernelAddresses + runtime;
    map.Each([&](EFI_MEMORY_DESCRIPTOR& one) {
        if (!(one.Attribute & EFI_MEMORY_RUNTIME)) return;
        one.VirtualStart = address;
        address += one.NumberOfPages * kPage;
    });
    System().RuntimeServices->SetVirtualAddressMap(map.bytes, map.stride, map.version, map.first);

    __movsb(reinterpret_cast<UINT8*>(&system), reinterpret_cast<const UINT8*>(&System()), sizeof(system));
    system.ConfigurationTable = tables;
    system.NumberOfTableEntries = 3;
    system.Hdr.CRC32 = 0;
    system.Hdr.CRC32 = Crc32(&system, system.Hdr.HeaderSize);

    arguments.memoryMap = static_cast<UINT32>(reinterpret_cast<UINT64>(map.first));
    arguments.memoryMapSize = static_cast<UINT32>(map.bytes);
    arguments.descriptorSize = static_cast<UINT32>(map.stride);
    arguments.descriptorVersion = map.version;
    arguments.tree = static_cast<UINT32>(tree);
    arguments.treeSize = head.tree.size;
    arguments.kernel = static_cast<UINT32>(kernel);
    arguments.kernelSize = static_cast<UINT32>(bytes);
    arguments.runtimePage = static_cast<UINT32>(runtime / kPage);
    arguments.runtimePages = static_cast<UINT32>(runtimePages);
    arguments.runtimeAddressPage = (kKernelAddresses + runtime) / kPage;
    arguments.systemTable = static_cast<UINT32>(reinterpret_cast<UINT64>(&system));
    arguments.slide = static_cast<UINT32>(slide);
    arguments.header = kernel + StartFile::kHeader;
    if (head.rootHash.size) arguments.rootHash = rootHash, arguments.rootHashSize = head.rootHash.size;
    if (head.manifest.size) arguments.manifest = manifest, arguments.manifestSize = head.manifest.size;
    EnterKernel(kernel + head.entry, reinterpret_cast<UINT64>(&arguments), pageTables, crossing);
}

}  // namespace
}  // namespace WM::Boot

extern "C" EFI_STATUS EFIAPI Main(EFI_HANDLE self, EFI_SYSTEM_TABLE* system) {
    using namespace WM::Boot;
    UseFirmware(*system);
    EFI_LOADED_IMAGE_PROTOCOL* program = nullptr;
    if (const EFI_STATUS status = Services().HandleProtocol(self, &kLoadedImage, reinterpret_cast<void**>(&program)); EFI_ERROR(status)) return status;
    static Report report{.mark = Report::kMark};
    static const StartFile none{};
    const char* reason = "there is nothing to start";
    if (File file; file.Open(program->DeviceHandle, L"\\EFI\\WSBoot\\start.bin")) reason = StartKernel(self, *program, file, report);
    else if (OtherStartWanted(none, report)) reason = "macOS wants another start";  // this start was only to ask
    Say("WSBoot: ");
    Say(reason);
    Say("\r\n");
    if (!report.wanted)
        for (UINT64 i = 0; i + 1 < sizeof(report.reason) && reason[i]; ++i) report.reason[i] = reason[i];
    // WSmacOS.exe reads it when the machine is off, and starts a new one when it was a restart.
    Disk disk;
    const bool written = disk.Open(Report::kBootDisk) && disk.Write(Report::kPlace, &report, sizeof(report));
    System().RuntimeServices->ResetSystem(written && report.wanted ? EfiResetCold : EfiResetShutdown, EFI_SUCCESS, 0, nullptr);
    return EFI_ABORTED;
}
