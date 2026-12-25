// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "Tables.h"

namespace WM::Boot {
namespace {

#pragma pack(push, 1)
struct RootPointer { char mark[8]; UINT8 checksum; char maker[6]; UINT8 revision; UINT32 old, bytes; UINT64 list; UINT8 wideChecksum, reserved[3]; };
struct Table { char name[4]; UINT32 bytes; UINT8 revision, checksum; char rest[26]; };
struct SmbiosEntry {
    char mark[4]; UINT8 checksum, bytes, major, minor; UINT16 largest; UINT8 revision, area[5];
    char middle[5]; UINT8 middleChecksum; UINT16 tableBytes; UINT32 table; UINT16 count; UINT8 version;
};
#pragma pack(pop)
static_assert(sizeof(RootPointer) == 36 && sizeof(Table) == 36 && sizeof(SmbiosEntry) == 31);

bool Same(const char* a, const char* b, int count) {
    while (count && *a == *b) ++a, ++b, --count;
    return !count;
}

// Makes the sum of all bytes zero.
void Seal(void* data, UINT64 bytes, UINT8& checksum) {
    checksum = 0;
    UINT8 sum = 0;
    for (UINT64 i = 0; i < bytes; ++i) sum += static_cast<const UINT8*>(data)[i];
    checksum = static_cast<UINT8>(-sum);
}

// The description of the ACPI device `name` in the byte code from `at` to `end`; what follows its name.
struct Range { char *at, *end; };
Range FindDevice(Range code, const char* name) {
    for (; code.end - code.at > 12; ++code.at) {
        if (static_cast<UINT8>(code.at[0]) != 0x5B || static_cast<UINT8>(code.at[1]) != 0x82) continue;
        char* at = code.at + 2;
        const int more = static_cast<UINT8>(*at) >> 6;  // bytes of the length after the first
        INT64 length = more ? *at & 0x0F : *at & 0x3F;
        for (int i = 1; i <= more; ++i) length |= static_cast<INT64>(static_cast<UINT8>(at[i])) << (8 * i - 4);
        char* const end = at + length;
        at += more + 1;
        while (*at == '\\' || *at == '^') ++at;
        if (*at == 0x2E) at += 5;  // two names: the last one counts
        else if (*at == 0x2F) at += 2 + 4 * (at[1] - 1);
        if (end > at && end <= code.end && at + 4 <= end && Same(at, name, 4)) return {at + 4, end};
    }
    return {};
}

void Apply(Table& table, const Rename* renames, UINT64 count) {
    char* const first = reinterpret_cast<char*>(&table);
    for (UINT64 i = 0; i < count; ++i) {
        Range device = FindDevice({first + sizeof(Table), first + table.bytes}, renames[i].device);
        for (; device.end - device.at >= 4; ++device.at) {
            if (!Same(device.at, renames[i].from, 4)) continue;
            for (int k = 0; k < 4; ++k) device.at[k] = renames[i].to[k];
            break;
        }
    }
    Seal(&table, table.bytes, table.checksum);
}

}  // namespace

UINT64 PrepareAcpi(UINT8* more, UINT32 moreBytes, const Rename* renames, UINT64 renameCount) {
    RootPointer* root = nullptr;
    for (UINTN i = 0; i < System().NumberOfTableEntries; ++i)
        if (const auto& one = System().ConfigurationTable[i]; one.VendorGuid.Data1 == kAcpi2.Data1 && one.VendorGuid.Data2 == kAcpi2.Data2) root = static_cast<RootPointer*>(one.VendorTable);
    if (!root || !Same(root->mark, "RSD PTR ", 8) || root->revision < 2 || !root->list) return 0;
    auto& list = *reinterpret_cast<Table*>(root->list);
    if (!Same(list.name, "XSDT", 4) || list.bytes < sizeof(Table)) return 0;

    UINT32 added = 0;
    for (UINT32 at = 0; at < moreBytes; ++added) {
        const auto& table = *reinterpret_cast<const Table*>(more + at);
        if (moreBytes - at < sizeof(Table) || table.bytes < sizeof(Table) || table.bytes > moreBytes - at) return 0;
        at += table.bytes;
    }
    // Memory that the kernel keeps for ACPI, below 4 GB as everything there.
    EFI_PHYSICAL_ADDRESS memory = 0xFFFFFFFF;
    const UINT64 listBytes = list.bytes + added * sizeof(UINT64);
    if (EFI_ERROR(Services().AllocatePages(AllocateMaxAddress, EfiACPIReclaimMemory, (PageUp(listBytes) + PageUp(moreBytes)) / kPage, &memory))) return 0;
    auto& newList = *reinterpret_cast<Table*>(memory);
    __movsb(reinterpret_cast<UINT8*>(&newList), reinterpret_cast<const UINT8*>(&list), list.bytes);
    auto* entries = reinterpret_cast<UINT64*>(memory + sizeof(Table));
    bool found = false;
    for (UINT32 i = 0; i < (list.bytes - sizeof(Table)) / sizeof(UINT64); ++i, ++entries) {
        const auto* const table = reinterpret_cast<const UINT8*>(*entries);
        if (!Same(reinterpret_cast<const char*>(table), "FACP", 4)) continue;
        constexpr int kCode = 40, kWideCode = 140;  // where the description of the devices (DSDT) is
        UINT64 code = *reinterpret_cast<const UINT64*>(table + kWideCode);
        if (!code) code = *reinterpret_cast<const UINT32*>(table + kCode);
        if (!code || !Same(reinterpret_cast<const char*>(code), "DSDT", 4)) return 0;
        Apply(*reinterpret_cast<Table*>(code), renames, renameCount);
        found = true;
    }
    if (!found) return 0;
    const UINT64 copies = memory + PageUp(listBytes);
    __movsb(reinterpret_cast<UINT8*>(copies), more, moreBytes);
    for (UINT64 at = copies; at < copies + moreBytes; at += reinterpret_cast<const Table*>(at)->bytes) *entries++ = at;
    newList.bytes = static_cast<UINT32>(listBytes);
    Seal(&newList, newList.bytes, newList.checksum);
    root->list = memory;
    root->old = 0;
    constexpr UINT64 kOldBytes = 20;
    Seal(root, kOldBytes, root->checksum);
    Seal(root, root->bytes, root->wideChecksum);
    return reinterpret_cast<UINT64>(root);
}

void WriteSmbios(const UINT8* tables, UINT32 bytes, UINT64 to, UINT64 entry) {
    __movsb(reinterpret_cast<UINT8*>(to), tables, bytes);
    SmbiosEntry head{{'_', 'S', 'M', '_'}, 0, sizeof(SmbiosEntry), 3, 2, 0, 0, {}, {'_', 'D', 'M', 'I', '_'}, 0, static_cast<UINT16>(bytes), static_cast<UINT32>(to), 0, 0x32};
    for (UINT32 at = 0; at + 4 <= bytes; ++head.count) {  // a table: its fixed part, then texts, then an empty one
        const UINT32 start = at;
        at += tables[at + 1];
        while (at + 1 < bytes && (tables[at] || tables[at + 1])) ++at;
        at += 2;
        if (at - start > head.largest) head.largest = static_cast<UINT16>(at - start);
    }
    constexpr UINT64 kMiddle = 16;
    Seal(head.middle, sizeof(head) - kMiddle, head.middleChecksum);
    Seal(&head, sizeof(head), head.checksum);
    __movsb(reinterpret_cast<UINT8*>(entry), reinterpret_cast<const UINT8*>(&head), sizeof(head));
}

}  // namespace WM::Boot
