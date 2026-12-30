// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "vmm/Computer.h"
#include "support/Common.h"
#include "support/Handle.h"
#include <WinSock2.h>
#include <ws2ipdef.h>
#include <Windows.h>
#include <intrin.h>
#include <iphlpapi.h>
#include <winternl.h>
#include <algorithm>
#include <cstring>
#include <format>
#include <memory>
#include <set>

#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "iphlpapi.lib")
#pragma comment(lib, "ntdll.lib")

namespace WM::Vmm {
namespace {

std::wstring RegistryText(const wchar_t* key, const wchar_t* name) {
    wchar_t value[256]{};
    DWORD bytes = sizeof value;
    return RegGetValueW(HKEY_LOCAL_MACHINE, key, name, RRF_RT_REG_SZ, nullptr, value, &bytes) == ERROR_SUCCESS ? value : L"";
}

std::wstring RegistryNumber(const wchar_t* key, const wchar_t* name) {
    DWORD value = 0, bytes = sizeof value;
    return RegGetValueW(HKEY_LOCAL_MACHINE, key, name, RRF_RT_REG_DWORD, nullptr, &value, &bytes) == ERROR_SUCCESS ? std::to_wstring(value) : L"not set";
}

// What our work for the processor of macOS and Apple's own choices depend on.
std::wstring Features() {
    struct Feature { const wchar_t* name; unsigned leaf, sub; int part, bit; };
    static constexpr Feature kFeatures[]{
        {L"sse4.2", 1, 0, 2, 20},
        {L"aes", 1, 0, 2, 25},
        {L"pclmul", 1, 0, 2, 1},
        {L"movbe", 1, 0, 2, 22},
        {L"avx", 1, 0, 2, 28},
        {L"fma", 1, 0, 2, 12},
        {L"rdrand", 1, 0, 2, 30},
        {L"avx2", 7, 0, 1, 5},
        {L"bmi2", 7, 0, 1, 8},
        {L"adx", 7, 0, 1, 19},
        {L"rdseed", 7, 0, 1, 18},
        {L"sha", 7, 0, 1, 29},
        {L"erms", 7, 0, 1, 9},
        {L"fsrm", 7, 0, 3, 4},
        {L"invpcid", 7, 0, 1, 10},
        {L"avx512f", 7, 0, 1, 16},
        {L"avx512dq", 7, 0, 1, 17},
        {L"avx512bw", 7, 0, 1, 30},
        {L"avx512vl", 7, 0, 1, 31},
        {L"avx512ifma", 7, 0, 1, 21},
        {L"avx512vbmi", 7, 0, 2, 1},
        {L"gfni", 7, 0, 2, 8},
        {L"vaes", 7, 0, 2, 9},
        {L"vpclmul", 7, 0, 2, 10},
        {L"avxvnni", 7, 1, 0, 4},
        {L"sha512", 7, 1, 0, 0},
        {L"avx10", 7, 1, 3, 19},
        {L"hybrid", 7, 0, 3, 15},
        {L"rdtscp", 0x80000001, 0, 3, 27},
        {L"1gbpages", 0x80000001, 0, 3, 26},
        {L"svm", 0x80000001, 0, 2, 2},
        {L"invtsc", 0x80000007, 0, 3, 8},
        {L"clzero", 0x80000008, 0, 1, 0}};
    std::wstring text = L"features:";
    for (const Feature& f : kFeatures)
        if (Cpuid(f.leaf & 0x80000000u)[0] >= static_cast<int>(f.leaf) && Cpuid(f.leaf, f.sub)[static_cast<std::size_t>(f.part)] >> f.bit & 1)
            text += std::format(L" {}", f.name);
    return text;
}

// "8 processors, 8 cores in 2 kinds"
std::wstring Topology() {
    DWORD bytes = 0;
    GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &bytes);
    const auto buffer = std::make_unique<std::byte[]>(bytes);
    std::size_t cores = 0;
    std::set<BYTE> kinds;
    if (bytes && GetLogicalProcessorInformationEx(RelationProcessorCore, reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buffer.get()), &bytes))
        for (DWORD at = 0; at < bytes; ++cores) {
            const auto* core = reinterpret_cast<const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(buffer.get() + at);
            kinds.insert(core->Processor.EfficiencyClass);
            at += core->Size;
        }
    return std::format(L"{} processors, {} cores in {} kinds", GetActiveProcessorCount(ALL_PROCESSOR_GROUPS), cores, kinds.size());
}

void AddDisplayDrivers(std::vector<std::wstring>& lines) {
    constexpr wchar_t kClass[] = L"SYSTEM\\CurrentControlSet\\Control\\Class\\{4d36e968-e325-11ce-bfc1-08002be10318}";
    for (int i = 0; i < 32; ++i) {
        const std::wstring key = std::format(L"{}\\{:04}", kClass, i);
        if (const std::wstring name = RegistryText(key.c_str(), L"DriverDesc"); !name.empty())
            lines.push_back(
                std::format(
                    L"graphics: {}, driver {} of {}, {}", name, RegistryText(key.c_str(), L"DriverVersion"), RegistryText(key.c_str(), L"DriverDate"),
                    RegistryText(key.c_str(), L"MatchingDeviceId")));
    }
}

std::wstring ServiceState(SC_HANDLE manager, const wchar_t* name) {
    static constexpr const wchar_t* kStates[]{L"unknown", L"stopped", L"starting", L"stopping", L"running", L"continuing", L"pausing", L"paused"};
    const SC_HANDLE service = manager ? OpenServiceW(manager, name, SERVICE_QUERY_STATUS | SERVICE_QUERY_CONFIG) : nullptr;
    if (!service) return std::format(L"service {}: missing", name);
    SERVICE_STATUS status{};
    QueryServiceStatus(service, &status);
    alignas(QUERY_SERVICE_CONFIGW) std::byte buffer[8192];  // as much as Windows ever gives
    DWORD bytes = 0;
    const auto* config = reinterpret_cast<const QUERY_SERVICE_CONFIGW*>(buffer);
    const bool disabled = QueryServiceConfigW(service, reinterpret_cast<QUERY_SERVICE_CONFIGW*>(buffer), sizeof buffer, &bytes) &&
                          config->dwStartType == SERVICE_DISABLED;
    CloseServiceHandle(service);
    return std::format(L"service {}: {}{}", name, kStates[std::min<DWORD>(status.dwCurrentState, 7)], disabled ? L", disabled" : L"");
}

struct Adapter {
    std::wstring name, description;
    unsigned prefix;
    bool large;
};

// Whether the driver takes long sends whole. Where the adapter of Hyper-V does not, macOS sends to Windows several times slower;
// tuning programs and filter drivers turn that off.
bool TakesLargeSends(const IP_ADAPTER_ADDRESSES& adapter) {
    MIB_IPINTERFACE_ROW row{};
    row.Family = AF_INET;
    row.InterfaceLuid = adapter.Luid;
    // The first is that of old drivers, up to 64 KB; Hyper-V's has only the second.
    return GetIpInterfaceEntry(&row) == NO_ERROR && (row.TransmitOffload.TlLargeSendOffloadSupported || row.TransmitOffload.TlGiantSendOffloadSupported);
}

// Those that are connected and have an IPv4 address, once for each.
std::vector<Adapter> Adapters() {
    ULONG bytes = 1u << 15;
    std::unique_ptr<std::byte[]> buffer;
    ULONG result = ERROR_BUFFER_OVERFLOW;
    constexpr ULONG kFlags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
    for (int i = 0; i < 4 && result == ERROR_BUFFER_OVERFLOW; ++i) {
        buffer = std::make_unique<std::byte[]>(bytes);
        result = GetAdaptersAddresses(AF_INET, kFlags, nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.get()), &bytes);
    }
    std::vector<Adapter> adapters;
    if (result == NO_ERROR)
        for (const auto* a = reinterpret_cast<const IP_ADAPTER_ADDRESSES*>(buffer.get()); a; a = a->Next)
            for (const auto* address = a->FirstUnicastAddress; address && a->OperStatus == IfOperStatusUp; address = address->Next)
                adapters.push_back({a->FriendlyName, a->Description, address->OnLinkPrefixLength, TakesLargeSends(*a)});
    return adapters;
}

}  // namespace

std::array<int, 4> Cpuid(unsigned leaf, unsigned sub) {
    std::array<int, 4> r{};
    __cpuidex(r.data(), static_cast<int>(leaf), static_cast<int>(sub));
    return r;
}

unsigned CacheLeaf() {
    constexpr unsigned kIntel = 4, kAmd = 0x8000'001D;  // the same layout under two numbers
    return Cpuid(kIntel)[0] & 31 ? kIntel : kAmd;
}

std::wstring ProcessorName() {
    char name[49]{};
    for (unsigned i = 0; i < 3; ++i) std::memcpy(name + i * 16, Cpuid(0x8000'0002u + i).data(), 16);
    std::wstring text = FromUtf8(name);
    text.erase(0, text.find_first_not_of(L' '));
    text.erase(text.find_last_not_of(L' ') + 1);
    return text;
}

unsigned long WindowsBuild() {
    OSVERSIONINFOEXW info{sizeof info};
    using RtlGetVersionFn = LONG(WINAPI*)(OSVERSIONINFOEXW*);
    const auto get = reinterpret_cast<RtlGetVersionFn>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion")));
    return get && get(&info) == 0 ? info.dwBuildNumber : 0;
}

std::wstring WindowsName() {
    constexpr wchar_t kKey[] = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
    constexpr std::wstring_view kOld = L"Windows 10";
    const unsigned long build = WindowsBuild();
    std::wstring name = RegistryText(kKey, L"ProductName");
    if (build >= 22000 && name.starts_with(kOld)) name.replace(0, kOld.size(), L"Windows 11");  // which still calls itself Windows 10 there
    if (name.empty()) name = L"Windows";
    if (const std::wstring version = RegistryText(kKey, L"DisplayVersion"); !version.empty()) name += L" " + version;
    DWORD revision = 0, bytes = sizeof revision;
    RegGetValueW(HKEY_LOCAL_MACHINE, kKey, L"UBR", RRF_RT_REG_DWORD, nullptr, &revision, &bytes);
    return std::format(L"{} ({}.{})", name, build, revision);
}

std::vector<std::wstring> GreedyAdapters() {
    std::vector<std::wstring> names;
    for (Adapter& adapter : Adapters())
        if (adapter.prefix == 0) names.push_back(std::move(adapter.name));
    return names;
}

std::wstring SlowAdapter() {
    for (Adapter& adapter : Adapters())
        if (!adapter.large && (adapter.name == L"vEthernet (Default Switch)" || adapter.name == L"vEthernet (WSmacOS)")) return std::move(adapter.name);
    return {};
}

std::uint64_t LockableMb() {
    // winternl.h knows the older part of the structure; since Windows 8.1 four fields of 64 bits follow, this is the third.
    constexpr std::size_t kResidentAvailable = sizeof(SYSTEM_PERFORMANCE_INFORMATION) + 2 * sizeof(std::uint64_t);
    alignas(std::uint64_t) std::array<std::byte, 1024> room{};
    ULONG size = 0;
    std::uint64_t pages = 0;
    if (NtQuerySystemInformation(SystemPerformanceInformation, room.data(), static_cast<ULONG>(room.size()), &size) < 0 ||
        size < kResidentAvailable + sizeof pages)
        return 0;
    std::memcpy(&pages, room.data() + kResidentAvailable, sizeof pages);
    SYSTEM_INFO system{};
    GetSystemInfo(&system);
    return pages * system.dwPageSize >> 20;
}

std::vector<std::wstring> Facts() {
    std::vector<std::wstring> lines{WindowsName()};
    const unsigned id = static_cast<unsigned>(Cpuid(1)[0]), family = (id >> 8 & 15) + ((id >> 8 & 15) == 15 ? id >> 20 & 255 : 0),
                   model = (id >> 4 & 15) | (id >> 12 & 240);
    lines.push_back(std::format(L"processor: {}, family {} model {} stepping {}, {}", ProcessorName(), family, model, id & 15, Topology()));
    lines.push_back(Features());
    MEMORYSTATUSEX memory{sizeof memory};
    GlobalMemoryStatusEx(&memory);
    SYSTEM_POWER_STATUS power{};
    GetSystemPowerStatus(&power);
    lines.push_back(
        std::format(
            L"memory: {} MB, {} MB free, {} MB may still be used, {} MB may still be locked; {}", memory.ullTotalPhys >> 20, memory.ullAvailPhys >> 20,
            memory.ullAvailPageFile >> 20, LockableMb(), power.ACLineStatus == 0 ? L"on battery" : L"on mains"));
    AddDisplayDrivers(lines);
    return lines;
}

std::vector<std::wstring> Details(const std::wstring& folder) {
    std::vector<std::wstring> lines;
    for (const unsigned leaf : {0x40000000u, 0x40000001u, 0x40000003u, 0x40000004u, 0x40000005u, 0x40000006u, 0x4000000Au}) {
        const auto r = Cpuid(leaf);
        lines.push_back(
            std::format(
                L"hypervisor {:08x}: {:08x} {:08x} {:08x} {:08x}", leaf, static_cast<unsigned>(r[0]), static_cast<unsigned>(r[1]), static_cast<unsigned>(r[2]),
                static_cast<unsigned>(r[3])));
    }
    if (const SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT)) {
        for (const wchar_t* name : {L"vmcompute", L"vmms", L"hns", L"SharedAccess", L"HvHost"}) lines.push_back(ServiceState(manager, name));
        CloseServiceHandle(manager);
    }
    lines.push_back(
        L"memory integrity: " + RegistryNumber(L"SYSTEM\\CurrentControlSet\\Control\\DeviceGuard\\Scenarios\\HypervisorEnforcedCodeIntegrity", L"Enabled"));
    lines.push_back(L"Smart App Control: " + RegistryNumber(L"SYSTEM\\CurrentControlSet\\Control\\CI\\Policy", L"VerifiedAndReputablePolicyState"));
    lines.push_back(std::format(L"administrator: {}, can become one: {}", IsElevated() ? L"yes" : L"no", CanElevate() ? L"yes" : L"no"));
    for (const Adapter& a : Adapters())
        lines.push_back(
            std::format(
                L"network: {} ({}), prefix /{}{}{}", a.name, a.description, a.prefix, a.prefix ? L"" : L": claims every address",
                a.large ? L"" : L", no large sends"));

    ULARGE_INTEGER free{}, total{};
    wchar_t root[MAX_PATH]{}, system[32]{};
    GetVolumePathNameW(folder.c_str(), root, MAX_PATH);
    GetDiskFreeSpaceExW(root, &free, &total, nullptr);
    GetVolumeInformationW(root, nullptr, 0, nullptr, nullptr, nullptr, system, static_cast<DWORD>(std::size(system)));
    lines.push_back(std::format(L"drive of the machine: {}, {} GB, {} GB free", system, total.QuadPart >> 30, free.QuadPart >> 30));
    return lines;
}

}  // namespace WM::Vmm
