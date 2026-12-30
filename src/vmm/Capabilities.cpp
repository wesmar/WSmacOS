// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "vmm/Capabilities.h"
#include "support/Config.h"
#include "support/Handle.h"
#include "support/Text.h"
#include "vmm/Computer.h"
#include <Windows.h>
#include <algorithm>
#include <format>

#pragma comment(lib, "advapi32.lib")

namespace WM::Vmm {
namespace {

bool Exports(const wchar_t* dll, const char* function) {
    const HMODULE module = LoadLibraryExW(dll, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    const bool found = module && GetProcAddress(module, function);
    if (module) FreeLibrary(module);
    return found;
}

// Windows on ARM runs this program in emulation, which even claims to have AVX2.
bool OnArm() {
    USHORT process = 0, computer = 0;
    return IsWow64Process2(GetCurrentProcess(), &process, &computer) && computer != IMAGE_FILE_MACHINE_AMD64;
}

// The Host Compute Service, which every machine is created through.
bool ServiceInstalled(const wchar_t* name) {
    const SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!manager) return false;
    const SC_HANDLE service = OpenServiceW(manager, name, SERVICE_QUERY_STATUS);
    if (service) CloseServiceHandle(service);
    CloseServiceHandle(manager);
    return service != nullptr;
}

}  // namespace

Examined Examine() {
    Examined examined;
    std::vector<Capability>& list = examined.capabilities;
    const auto add = [&](Level level, UINT name, std::wstring detail) { list.push_back({level, Text::Get(name), std::move(detail)}); };
    const auto yes = [&](bool good, UINT name, UINT fine, UINT bad) { add(good ? Level::Success : Level::Error, name, Text::Get(good ? fine : bad)); };

    const DWORD build = WindowsBuild();
    add(build >= Config::kMinWindowsBuild ? Level::Success : Level::Error, IDS_CHECK_WINDOWS,
        build >= Config::kMinWindowsBuild ? WindowsName() : Text::Format(IDS_CHECK_WINDOWS_OLD, build, Config::kMinWindowsBuild));

    if (OnArm()) {  // no advice about the rest: nothing would help
        add(Level::Error, IDS_CHECK_PROCESSOR, Text::Get(IDS_CHECK_ARM));
        return examined;
    }
    // macOS 26 needs AVX2; its Metal and graphics code does not start without it.
    const bool avx2 = (Cpuid(7)[1] & (1 << 5)) != 0;
    add(avx2 ? Level::Success : Level::Error, IDS_CHECK_PROCESSOR, avx2 ? ProcessorName() : Text::Format(IDS_CHECK_NO_AVX2, ProcessorName()));

    MEMORYSTATUSEX memory{sizeof memory};
    GlobalMemoryStatusEx(&memory);
    add(memory.ullTotalPhys >= 15ull << 30 ? Level::Success : Level::Warning, IDS_CHECK_MEMORY,
        Text::Format(IDS_CHECK_MEMORY_STATE, FormatBytes(memory.ullTotalPhys), FormatBytes(memory.ullAvailPhys)));

    if (auto cards = Gpu::Cards()) {
        examined.cards = std::move(*cards);
        const auto chosen = std::ranges::find_if(examined.cards, &Gpu::Card::chosen);
        if (chosen != examined.cards.end())
            add(chosen->processor ? Level::Warning : Level::Success, IDS_CHECK_GRAPHICS,
                chosen->processor ? Text::Format(IDS_CHECK_NO_CARD, chosen->name) : Text::Format(IDS_CHECK_CARD, chosen->name, chosen->vulkan));
        else if (examined.cards.empty() || examined.cards.front().lacks.empty()) add(Level::Error, IDS_CHECK_GRAPHICS, Text::Get(IDS_CHECK_NO_DRIVER));
        else add(Level::Error, IDS_CHECK_GRAPHICS, Text::Format(IDS_CHECK_OLD_DRIVER, examined.cards.front().name, examined.cards.front().lacks.front()));
    } else {
        add(Level::Warning, IDS_CHECK_GRAPHICS, cards.error());
    }

    const bool hypervisor = (Cpuid(1)[2] & (1 << 31)) != 0;
    yes(hypervisor, IDS_CHECK_HYPERVISOR, IDS_CHECK_RUNNING, IDS_CHECK_NO_HYPERVISOR);
    // Its service creates the machine, its library lets our devices into it.
    yes(ServiceInstalled(L"vmcompute") && Exports(L"vmdevicehost.dll", "HdvInitializeDeviceHostEx") &&
            Exports(L"vmdevicehost.dll", "HdvCreateSectionBackedMmioRange"),
        IDS_CHECK_PLATFORM, IDS_CHECK_PRESENT, IDS_CHECK_ENABLE_PLATFORM);
    if (const std::wstring slow = SlowAdapter(); !slow.empty()) add(Level::Warning, IDS_CHECK_NETWORK, Text::Format(IDS_CHECK_SLOW_NETWORK, slow));
    return examined;
}

}  // namespace WM::Vmm
