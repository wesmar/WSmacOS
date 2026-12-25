// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "Variables.h"

namespace WM::Boot {
namespace {

EFI_GUID kApple{0x7C436110, 0xAB2A, 0x4BBB, {0xA8, 0x80, 0xFE, 0x41, 0x99, 0x5C, 0x9F, 0x82}};

CHAR16* Name(const wchar_t* name) { return reinterpret_cast<CHAR16*>(const_cast<wchar_t*>(name)); }

// The bytes of the value; 0: there is none.
UINT64 Get(const wchar_t* name, EFI_GUID& group, void* to, UINT64 room) {
    UINTN size = room;
    return EFI_ERROR(System().RuntimeServices->GetVariable(Name(name), &group, nullptr, &size, to)) ? 0 : size;
}

bool Exists(const wchar_t* name, EFI_GUID& group) {
    UINTN size = 0;
    return System().RuntimeServices->GetVariable(Name(name), &group, nullptr, &size, nullptr) == EFI_BUFFER_TOO_SMALL;
}

}  // namespace

void SetVariables(const Variable* all, UINT32 count) {
    for (UINT32 number = 0; number < count; ++number) {
        const Variable& one = all[number];
        wchar_t name[sizeof(one.name)];
        for (UINT32 i = 0; i < sizeof(one.name); ++i) name[i] = static_cast<wchar_t>(one.name[i]);
        name[sizeof(one.name) - 1] = 0;
        EFI_GUID group;
        __movsb(reinterpret_cast<UINT8*>(&group), one.group, sizeof(group));
        const UINTN size = Smaller(one.size, sizeof(one.value));
        const UINT32 access = EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS | (one.kept ? EFI_VARIABLE_NON_VOLATILE : 0);
        if (EFI_ERROR(System().RuntimeServices->SetVariable(Name(name), &group, access, size, const_cast<UINT8*>(one.value))))
            Note("the firmware refuses variable ", number);
    }
}

bool OtherStartWanted(const StartFile& head, Report& report) {
    report.usualBytes = static_cast<UINT32>(Get(L"efi-boot-device-data", kApple, report.usual, sizeof(report.usual)));
    report.nextBytes = static_cast<UINT32>(Get(L"efi-boot-next-data", kApple, report.next, sizeof(report.next)));
    const bool recovery = Exists(L"recovery-boot-mode", kApple) || Exists(L"internet-recovery-mode", kApple);
    const wchar_t* const requests[]{L"efi-boot-next-data", L"efi-boot-next", L"recovery-boot-mode", L"internet-recovery-mode"};
    for (const wchar_t* request : requests) (void)System().RuntimeServices->SetVariable(Name(request), &kApple, 0, 0, nullptr);
    if (head.once) return false;
    const bool other = Checksum(report.usual, report.usualBytes) != head.usual;
    report.wanted = recovery ? Report::kRecovery : report.nextBytes ? Report::kNext : other ? Report::kUsual : Report::kNothing;
    return report.wanted != Report::kNothing;
}

void ReadPreferences(KernelArguments& arguments) {
    UINT32 protection = 0;
    if (Get(L"csr-active-config", kApple, &protection, sizeof(protection)) == sizeof(protection)) arguments.protection = protection;

    // Behind the arguments that this program needs, so that those of the user win.
    UINT64 end = 0;
    while (arguments.commandLine[end]) ++end;
    if (end + 2 >= sizeof(arguments.commandLine)) return;
    char* const rest = arguments.commandLine + end + 1;
    const UINT64 room = sizeof(arguments.commandLine) - end - 2, size = Get(L"boot-args", kApple, rest, room);
    if (!size) return;
    rest[size] = 0;
    // The variable may hold the same ones.
    UINT64 same = 0;
    while (same < end && rest[same] == arguments.commandLine[same]) ++same;
    const bool known = same == end && !rest[same];
    if (!known) arguments.commandLine[end] = ' ';
}

}  // namespace WM::Boot
