// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "boot/KernelPatches.h"
#include "boot/Collection.h"
#include "support/Text.h"
#include <algorithm>
#include <array>
#include <bit>
#include <format>
#include <initializer_list>
#include <optional>
#include <utility>
#include <vector>

namespace WM::Boot {
namespace {

using namespace MachO;

constexpr int kAny = -1;  // in a pattern: every byte
using Code = std::initializer_list<int>;

struct Change {
    std::uint64_t at;
    std::vector<std::uint8_t> bytes;
};

struct Room {  // code of the kernel that never runs
    std::uint64_t at;
    std::size_t bytes;
};

class Patcher {
public:
    explicit Patcher(Reader file) : m_file(file), m_collection(file) {}

    [[nodiscard]] std::uint64_t Function(std::string_view name, std::string_view owner = kKernel) {
        const Module* const module = m_collection.Find(owner);
        const std::uint64_t address = module ? module->Find(name) : 0;
        if (!address) throw Corrupt{std::format(L"its kernel has no function {}", FromUtf8(name))};
        return address;
    }
    // Every place in the function `name` that looks like `code`; there have to be `count`, if given. `owner`: the
    // kernel or one of Apple's kexts.
    std::vector<std::uint64_t> InFunction(std::string_view name, Code code, std::optional<std::size_t> count, std::string_view owner = kKernel) {
        const std::uint64_t address = Function(name, owner);
        return Search(OffsetOf(m_collection.segments(), address), m_collection.Find(owner)->EndOf(address) - address, code, count, name);
    }
    // The only place in the constants of the kernel with this text; '\0' counts.
    std::uint64_t InConstants(std::string_view text) {
        std::uint64_t found = 0;
        EachCommand(m_file, m_collection.kernel(), [&](const Command& command, std::uint64_t at) {
            if (command.type != kSegment) return;
            const auto segment = m_file.Get<Segment>(at);
            if (Name(segment.name) != "__TEXT") return;
            const auto part = m_file.Part(segment.offset, segment.fileSize);
            for (auto from = part.begin(); (from = std::search(from, part.end(), text.begin(), text.end())) != part.end(); ++from) {
                if (found) throw Corrupt{L"a text of its kernel is there twice"};
                found = segment.offset + static_cast<std::uint64_t>(from - part.begin());
            }
        });
        if (!found) throw Corrupt{std::format(L"its kernel does not have the text {}", FromUtf8(text.substr(0, text.find('\0'))))};
        return found;
    }
    // Overwrites `space` bytes: the new code, and nothing to do in the rest.
    void Write(std::uint64_t at, std::vector<std::uint8_t> code, std::size_t space) {
        constexpr std::uint8_t kNothing = 0x90;
        if (code.size() > space) throw Corrupt{L"a change of its kernel does not fit"};
        code.resize(space, kNothing);
        m_changes.push_back({at, std::move(code)});
    }
    void Write(std::uint64_t at, std::string_view text) { m_changes.push_back({at, {text.begin(), text.end()}}); }

    // What an instruction names relative to itself: `at` is the place in the file of its last four bytes.
    [[nodiscard]] std::uint64_t Target(std::uint64_t at) const {
        return AddressOf(at) + 4 + static_cast<std::uint64_t>(static_cast<std::int64_t>(m_file.Get<std::int32_t>(at)));
    }
    [[nodiscard]] std::uint64_t AddressOf(std::uint64_t at) const {
        for (const auto& [segment, command] : m_collection.segments())
            if (at >= segment.offset && at - segment.offset < segment.fileSize) return segment.address + (at - segment.offset);
        throw Corrupt{L"a place of its kernel has no address"};
    }

    [[nodiscard]] const std::vector<Change>& changes() const noexcept { return m_changes; }

private:
    std::vector<std::uint64_t> Search(std::uint64_t start, std::uint64_t bytes, Code code, std::optional<std::size_t> count, std::string_view name) const {
        const auto part = m_file.Part(start, bytes);
        std::vector<std::uint64_t> places;
        for (std::size_t at = 0; at + code.size() <= part.size(); ++at)
            if (std::ranges::equal(code, part.subspan(at, code.size()), [](int wanted, std::uint8_t byte) { return wanted == kAny || wanted == byte; }))
                places.push_back(start + at);
        if (count && places.size() != *count) throw Corrupt{std::format(L"its function {} is not the known one", FromUtf8(name))};
        return places;
    }

    Reader m_file;
    Collection m_collection;
    std::vector<Change> m_changes;
};

// The kernel can take the speed of its clocks from a hypervisor, but asks the way VMware answers (CPUID
// 0x40000010). Hyper-V has two registers for them. Without this it would read registers of Intel's
// processors that a virtual machine does not have.
void ReadClocksFromHyperV(Patcher& kernel) {
    static constexpr Code kQuestion{0x81, 0xFB, 0x10, 0x00, 0x00, 0x40,  // cmp ebx, 40000010h   ; does the hypervisor know this leaf?
                             0x72, kAny,                         // jb ...
                             0xB8, 0x10, 0x00, 0x00, 0x40,       // mov eax, 40000010h
                             0x31, 0xDB, 0x31, 0xC9, 0x31, 0xD2, 0x0F, 0xA2};
    static constexpr Code kResult{0x89, 0x05, kAny, kAny, kAny, kAny,   // mov [tsc frequency], eax   ; in kHz
                           0x89, 0x1D, kAny, kAny, kAny, kAny};  // mov [bus frequency], ebx
    const std::uint64_t from = kernel.InFunction("_cpuid_vmm_info", kQuestion, 1).front();
    const std::uint64_t to = kernel.InFunction("_cpuid_vmm_info", kResult, 1).front();
    if (to < from) throw Corrupt{L"its function _cpuid_vmm_info is not the known one"};
    kernel.Write(from, {
        0xBB, 0xE8, 0x03, 0x00, 0x00,        // mov ebx, 1000
        0xB9, 0x22, 0x00, 0x00, 0x40,        // mov ecx, HV_X64_MSR_TSC_FREQUENCY
        0x0F, 0x32,                          // rdmsr
        0x48, 0xC1, 0xE2, 0x20,              // shl rdx, 32
        0x48, 0x09, 0xD0,                    // or  rax, rdx
        0x31, 0xD2,                          // xor edx, edx
        0x48, 0xF7, 0xF3,                    // div rbx
        0x89, 0xC6,                          // mov esi, eax
        0xB9, 0x23, 0x00, 0x00, 0x40,        // mov ecx, HV_X64_MSR_APIC_FREQUENCY
        0x0F, 0x32,                          // rdmsr
        0x31, 0xD2,                          // xor edx, edx         ; 200 MHz
        0xF7, 0xF3,                          // div ebx
        0x89, 0xC3,                          // mov ebx, eax
        0x89, 0xF0,                          // mov eax, esi
    }, static_cast<std::size_t>(to - from));
}

// macOS runs only on processors it knows. The features stay those of the real one; its model becomes the
// last Intel desktop processor Apple used (Comet Lake). OSXSAVE is what the kernel switches on later.
void NameKnownProcessor(Patcher& kernel) {
    static constexpr Code kRead{0xB9, 0x8B, 0x00, 0x00, 0x00, 0x31, 0xC0, 0x31, 0xD2, 0x0F, 0x30,                       // microcode register = 0
                         0xB8, 0x01, 0x00, 0x00, 0x00, 0x31, 0xDB, 0x31, 0xC9, 0x31, 0xD2, 0x0F, 0xA2};          // cpuid(1)
    kernel.Write(kernel.InFunction("_cpuid_set_info", kRead, 1).front(), {
        0xB8, 0x01, 0x00, 0x00, 0x00,        // mov eax, 1
        0x31, 0xC9,                          // xor ecx, ecx
        0x0F, 0xA2,                          // cpuid
        0x0F, 0xBA, 0xE9, 0x1B,              // bts ecx, 27          ; OSXSAVE
        0xB8, 0x55, 0x06, 0x0A, 0x00,        // mov eax, 0A0655h
    }, kRead.size());
}

// The kernel compares three descriptions of the processor and stops when they disagree: the number of cores
// and threads (a register that Hyper-V does not have), the layout in CPUID, and the processors in the ACPI
// tables. CPUID follows the real computer, with or without two threads in a core. So the kernel gets one
// description that is always true for a virtual machine: every processor is a core, all share the last cache.
Room CountProcessors(Patcher& kernel, unsigned processors) {
    constexpr std::string_view kFunction = "_cpuid_set_info";
    constexpr std::size_t kRegister = 7, kLogical = 13, kCount = 23, kRest = 40;  // where the parts of the patterns begin
    static constexpr Code kRead{0xB9, 0x35, 0x00, 0x00, 0x00, 0x0F, 0x32};        // mov ecx, MSR_CORE_THREAD_COUNT; rdmsr
    static constexpr Code kLayout{0x0F, 0xB6, 0xC3,                               // movzx eax, bl       ; threads in CPUID
                                  0xB9, 0x01, 0x00, 0x00, 0x00, 0x0F, 0x45, 0xC8,  // mov ecx, 1; cmovne ecx, eax
                                  0x89, 0x0D, kAny, kAny, kAny, kAny};            // mov [logical], ecx
    static constexpr Code kStore{0xB9, 0x35, 0x00, 0x00, 0x00, 0x0F, 0x32, 0x09, 0xC2, 0xB9, 0x01, 0x00, 0x01, 0x00, 0x0F, 0x45, 0xC8,
                                 0x0F, 0xB7, 0xC1, 0xC1, 0xE9, 0x10,
                                 0x89, 0x0D, kAny, kAny, kAny, kAny,              // mov [cores], ecx
                                 0x89, 0x05, kAny, kAny, kAny, kAny,              // mov [threads], eax
                                 0xE8, kAny, kAny, kAny, kAny,                    // call cpuid_set_cache_info
                                 0x83, 0x3D, kAny, kAny, kAny, kAny, 0x00,        // cmp [debug], 0
                                 0x0F, 0x84, kAny, kAny, kAny, kAny};             // je after the messages
    const auto count = static_cast<std::uint8_t>(processors);
    for (const std::uint64_t at : kernel.InFunction(kFunction, kRead, 2))
        kernel.Write(at, {0xB8, count, 0x00, count, 0x00, 0x31, 0xD2}, kRegister);  // mov eax, cores << 16 | threads; xor edx, edx

    // The fields of the kernel's description (i386_cpu_info_t), as distances from the number of cores
    // in the layout. The messages for debugging make room for the new code.
    constexpr int kCacheL3 = -0x48, kCores = 0, kThreads = 4, kSharedL1I = 0xC, kSharedL1D = 0x10, kSharedL2 = 0x14, kSharedL3 = 0x18, kActiveCores = 0xC8;
    const std::uint64_t logical = kernel.InFunction(kFunction, kLayout, 1).front() + kLogical;
    const std::uint64_t store = kernel.InFunction(kFunction, kStore, 1).front(), rest = store + kRest;
    const std::uint64_t cores = kernel.Target(logical) - kThreads;
    if (kernel.Target(store + kCount + 2) != cores + kActiveCores) throw Corrupt{L"its description of the processor is not the known one"};
    const std::uint64_t base = kernel.AddressOf(rest), space = kernel.Target(rest + 9) - base;
    if (space > 256) throw Corrupt{L"its messages about the processor are not the known ones"};

    // The caches count identifiers of processors, which may have gaps, so there is always room for 16.
    const auto room = static_cast<std::uint8_t>(std::bit_ceil(std::max(processors, 16u)));
    std::vector<std::uint8_t> code;
    const auto field = [&](std::initializer_list<std::uint8_t> instruction, int which, int after = 0) {
        code.insert(code.end(), instruction);
        const auto away = static_cast<std::uint32_t>(cores + which - (base + code.size() + 4 + after));
        for (int i = 0; i < 4; ++i) code.push_back(static_cast<std::uint8_t>(away >> 8 * i));
    };
    code = {0xB9, room, 0x00, 0x00, 0x00,        // mov ecx, room
            0xB8, 0x01, 0x00, 0x00, 0x00};       // mov eax, 1
    field({0x89, 0x0D}, kCores);                 // mov [cores in the layout], ecx
    field({0x89, 0x0D}, kThreads);               // mov [threads in the layout], ecx
    field({0x89, 0x05}, kSharedL1I);             // mov [processors that share it], eax
    field({0x89, 0x05}, kSharedL1D);
    field({0x89, 0x05}, kSharedL2);
    field({0x89, 0x0D}, kSharedL3);              // mov [...], ecx
    field({0x83, 0x3D}, kCacheL3, 1);            // cmp [size of the third cache], 0
    code.insert(code.end(), {0x00, 0x75, 0x06});  // jne +6
    field({0x89, 0x0D}, kSharedL2);              // mov [...], ecx       ; the second is the last
    const std::size_t end = code.size() + 2;
    if (space < end || space - end > 0x7F) throw Corrupt{L"its messages about the processor are not the known ones"};
    code.insert(code.end(), {0xEB, static_cast<std::uint8_t>(space - end)});  // jmp to what followed the messages
    kernel.Write(rest, std::move(code), end);
    return {rest + end, static_cast<std::size_t>(space - end)};
}

// Registers of Intel's processors that others do not have, and what the kernel is told instead. Their values
// mean nothing in a virtual machine: the speed of the processor, its microcode, how a socket is wired.
void AcceptEveryMaker(Patcher& kernel, unsigned cacheLeaf) {
    static constexpr Code kMaker{0xE8, kAny, kAny, kAny, kAny, 0x85, 0xC0, 0x0F, 0x85, kAny, kAny, kAny, kAny,  // call strncmp; test eax, eax; jne panic
                                 0x31, 0xD2, 0xB3, 0x01};
    static constexpr Code kPlatform{0xB9, 0x17, 0x00, 0x00, 0x00, 0x0F, 0x32, 0xC1, 0xEA, 0x12};
    static constexpr Code kMicrocode{0xB9, 0x8B, 0x00, 0x00, 0x00, 0x0F, 0x32, 0x89, 0x15};
    static constexpr Code kSpeedWanted{0xB9, 0x99, 0x01, 0x00, 0x00, 0x0F, 0x32}, kSpeed{0xB9, 0x98, 0x01, 0x00, 0x00, 0x0F, 0x32};
    static constexpr Code kFastStrings{0xB9, 0xA0, 0x01, 0x00, 0x00, 0x0F, 0x32, 0x83, 0xE0, 0x01};
    static constexpr Code kVersion{0x25, 0xFC, 0x00, 0x00, 0x00, 0x83, 0xF8, 0x13, 0x0F, 0x86};  // and eax, 0FCh; cmp eax, 13h; jbe panic
    static constexpr Code kCaches{0xB8, 0x04, 0x00, 0x00, 0x00, 0x44, 0x89,
                                  0xF1, 0x44, 0x89, 0xE2, 0x0F, 0xA2};  // mov eax, 4; mov ecx, r14d; mov edx, r12d; cpuid
    constexpr std::size_t kRegister = 7;  // mov ecx, register; rdmsr
    kernel.Write(kernel.InFunction("_cpuid_set_info", kMaker, 1).front() + 5, {}, 8);
    kernel.Write(kernel.InFunction("_cpuid_set_info", kPlatform, 1).front(), {0x31, 0xC0, 0x31, 0xD2}, kRegister);      // xor eax, eax; xor edx, edx
    kernel.Write(kernel.InFunction("_cpuid_set_info", kMicrocode, 1).front(), {0xBA, 0x01, 0x00, 0x00, 0x00}, kRegister);  // mov edx, 1
    for (const Code& speed : {kSpeedWanted, kSpeed})
        for (const std::uint64_t at : kernel.InFunction("_i386_init", speed, 2)) kernel.Write(at, {0x31, 0xC0, 0x31, 0xD2}, kRegister);
    kernel.Write(kernel.InFunction("_commpage_post_ucode_update", kFastStrings, 1).front(), {0xB8, 0x01, 0x00, 0x00, 0x00}, kRegister);  // mov eax, 1
    kernel.Write(kernel.InFunction("_lapic_init", kVersion, 1).front() + 8, {}, 6);
    kernel.Write(
        kernel.InFunction("_cpuid_wa_required", kCaches, 1).front() + 1,
        {static_cast<std::uint8_t>(cacheLeaf), static_cast<std::uint8_t>(cacheLeaf >> 8), static_cast<std::uint8_t>(cacheLeaf >> 16),
         static_cast<std::uint8_t>(cacheLeaf >> 24)},
        4);
}

// The kexts of Apple use such registers too. As Linux does, a register that is not there reads as zero and
// takes every value, where macOS would stop. `room`: where the code for that goes.
void ForgiveMissingRegisters(Patcher& kernel, Room room) {
    constexpr int kProtection = 13;                                      // the error of the processor: general protection
    constexpr std::uint8_t kRdx = 0x10, kRax = 0x78, kRip = 0xA8;        // in x86_saved_state64_t
    const std::uint64_t debugger = kernel.Function("_kdp_i386_trap");    // the last that the kernel asks before it stops
    auto calls = kernel.InFunction("_kernel_trap", {0xE8, kAny, kAny, kAny, kAny, 0x85, 0xC0}, std::nullopt);
    std::erase_if(calls, [&](std::uint64_t at) { return kernel.Target(at + 1) != debugger; });
    if (calls.size() != 1) throw Corrupt{L"its function _kernel_trap is not the known one"};
    std::vector<std::uint8_t> code{
        0x83, 0xFF, kProtection,                          // cmp edi, 13
        0x75, 50,                                         // jne other
        0x48, 0x8B, 0x86, kRip, 0x00, 0x00, 0x00,         // mov rax, [rsi + rip]
        0x0F, 0xB7, 0x00,                                 // movzx eax, word [rax]
        0x3D, 0x0F, 0x32, 0x00, 0x00,                     // cmp eax, rdmsr
        0x74, 9,                                          // je read
        0x3D, 0x0F, 0x30, 0x00, 0x00,                     // cmp eax, wrmsr
        0x75, 26,                                         // jne other
        0xEB, 10,                                         // jmp skip
        0x31, 0xC0,                                       // read: xor eax, eax
        0x48, 0x89, 0x46, kRax,                           // mov [rsi + rax], rax
        0x48, 0x89, 0x46, kRdx,                           // mov [rsi + rdx], rax
        0x48, 0x83, 0x86, kRip, 0x00, 0x00, 0x00, 0x02,   // skip: add qword [rsi + rip], 2
        0xB8, 0x01, 0x00, 0x00, 0x00,                     // mov eax, 1          ; handled
        0xC3,                                             // ret
        0xE9};                                            // other: jmp kdp_i386_trap
    const auto distance = [](std::uint64_t to, std::uint64_t from) {
        const auto away = static_cast<std::uint32_t>(to - from);
        return std::array{
            static_cast<std::uint8_t>(away), static_cast<std::uint8_t>(away >> 8), static_cast<std::uint8_t>(away >> 16),
            static_cast<std::uint8_t>(away >> 24)};
    };
    const std::uint64_t here = kernel.AddressOf(room.at);
    code.append_range(distance(debugger, here + code.size() + 4));
    kernel.Write(room.at, std::move(code), room.bytes);
    const auto way = distance(here, kernel.AddressOf(calls.front()) + 5);
    kernel.Write(calls.front() + 1, {way.begin(), way.end()}, way.size());
}

// A kernel that cannot even restart, because it stopped before it knew how, turns in a circle for ever, and
// all that a person sees is a black picture. An error that the processor cannot report restarts the machine.
// The code takes the place of a message, which nobody reads.
void RestartAtAnyTime(Patcher& kernel, std::string& missing) {
    static constexpr Code kEnd{0x48, 0x8D, 0x05, kAny, kAny, kAny, kAny, 0x48, 0x8D, 0x3D, kAny, kAny, kAny, kAny,  // lea rax, ...; lea rdi, ...
                               0x48, 0x0F, 0x45, 0xF8, 0x31, 0xC0, 0xE8, kAny, kAny, kAny, kAny,         // cmovne rdi, rax; xor eax, eax; call printf
                               0x89, 0xDF, 0x31, 0xF6, 0xE8, kAny, kAny, kAny, kAny, 0x90, 0xEB, 0xFE};  // ...; call PEHaltRestartInternal; nop; jmp $
    constexpr std::uint8_t kMessage = 25, kCircle = 35, kSize = 37;
    try {
        const auto at = kernel.InFunction("_halt_all_cpus", kEnd, 1).front();
        kernel.Write(at, {0xEB, kMessage - 2,            // jmp to what followed the message
                          0x6A, 0x00, 0x6A, 0x00,        // push 0; push 0
                          0x0F, 0x01, 0x1C, 0x24,        // lidt [rsp]          ; there is no way to handle anything now
                          0xCC}, kMessage);              // int3
        kernel.Write(at + kCircle, {0xEB, static_cast<std::uint8_t>(2 - kSize)}, 2);
    } catch (const Corrupt&) {
        missing += " _halt_all_cpus";
    }
}

// kern.hv_vmm_present: programs of Apple refuse a part of their work in a virtual machine. The name
// changes its place with another one that nobody needs.
void HideVirtualMachine(Patcher& kernel) {
    using namespace std::string_view_literals;
    constexpr auto kCount = "hibernatecount\0"sv, kPresent = "hv_vmm_present\0"sv;
    static_assert(kCount.size() == kPresent.size());
    constexpr auto kBeforeCount = "hibernatehidready\0hibernatecount\0"sv, kBeforePresent = "boot session UUID\0hv_vmm_present\0"sv;
    kernel.Write(kernel.InConstants(kBeforeCount) + kBeforeCount.size() - kCount.size(), kPresent);
    kernel.Write(kernel.InConstants(kBeforePresent) + kBeforePresent.size() - kPresent.size(), kCount);
}

// Apple's driver reads the names of all firmware variables into 4096 bytes. Hyper-V's firmware takes
// 2048 at most: it answers "invalid parameter" after a few names, and macOS would have no variables.
void AskForShorterNames(Patcher& kernel) {
    static constexpr std::string_view kDriver = "com.apple.driver.AppleEFINVRAM", kFunction = "__ZN13AppleEFINVRAM17cacheAllVariablesEv";
    static constexpr Code kAllocate{0xBF, 0x00, 0x10, 0x00, 0x00, 0xE8};    // mov edi, 4096; call IOMalloc
    static constexpr Code kSize{0x41, 0xBF, 0x00, 0x10, 0x00, 0x00};        // mov r15d, 4096
    kernel.Write(kernel.InFunction(kFunction, kAllocate, 1, kDriver).front() + 1, {0x00, 0x04, 0x00, 0x00}, 4);  // 1024; it grows when a name is longer
    kernel.Write(kernel.InFunction(kFunction, kSize, 1, kDriver).front() + 2, {0x00, 0x04, 0x00, 0x00}, 4);
}

// When the kernel panics, Apple's driver sets a watchdog in the system controller of a real Mac. It is not
// there, so the driver would panic once more, and macOS would keep all processors busy for ever instead of
// starting again. A macOS without this function starts all the same.
void RestartAfterPanic(Patcher& kernel, std::string& missing) {
    static constexpr Code kStart{0x55, 0x48, 0x89, 0xE5, 0x48, 0x83, 0xEC, kAny, 0x31, 0xC0};  // push rbp; mov rbp, rsp; sub rsp, ...; xor eax, eax
    try {
        const auto at = kernel.InFunction("__ZN8AppleSMC28smcWriteKeyWithSMCAfterPanicEjhyPv", kStart, 1, "com.apple.driver.AppleSMC").front();
        kernel.Write(at, {0x31, 0xC0, 0xC3}, 4);  // xor eax, eax; ret      ; done
    } catch (const Corrupt&) {
        missing += " smcWriteKeyWithSMCAfterPanic";
    }
}

// The clock of this machine has 128 bytes of memory. Apple's driver copies them, and then reads 8 bytes from the second 128
// that a Mac has. Nothing uses them here. But the kernel puts a guard behind a few of its pieces of memory, chosen by chance,
// and when this was one of them, macOS stopped and had to start again.
void StayInsideTheClock(Patcher& kernel, std::string& missing) {
    static constexpr Code kRead{0x44, 0x8B, kAny, 0xB0, 0x00, 0x00, 0x00, 0x8B, kAny, 0xB4, 0x00, 0x00, 0x00};  // mov r13d, [rax+0B0h]; mov eax, [rax+0B4h]
    constexpr std::size_t kFirst = 3, kSecond = 9;
    try {
        const auto at = kernel.InFunction("__ZN8AppleRTC5startEP9IOService", kRead, 1, "com.apple.driver.AppleRTC").front();
        kernel.Write(at + kFirst, {0x30}, 1);
        kernel.Write(at + kSecond, {0x34}, 1);
    } catch (const Corrupt&) {
        missing += " AppleRTC::start";
    }
}

// FileVault would lock the user out for good: the password is asked for before macOS runs, where the machine
// has neither a picture nor a keyboard. Apple's file system may refuse it, and macOS then says so itself; here
// it always does for the volume with the user's data. Other volumes can be encrypted as ever.
void RefuseFileVault(Patcher& kernel) {
    static constexpr Code kData{0x66, 0x83, 0xB8, kAny, kAny, kAny, kAny, 0x40,  // cmp word ptr [rax+...], 40h   ; is it the volume "Data"?
                                0x0F, 0x85, kAny, kAny, kAny, kAny,              // jne ...                       ; no: allowed
                                0x49, 0x89, 0xFE, 0xBF, 0x10, 0x00, 0x00, 0x00, 0xE8};
    constexpr std::size_t kAnswer = 14;
    kernel.Write(kernel.InFunction("_apfs_filevault_allowed", kData, 1, "com.apple.filesystems.apfs").front() + kAnswer, {
        0x31, 0xC0,                          // xor eax, eax
        0x48, 0x83, 0xC4, 0x10,              // add rsp, 16
        0x5B, 0x41, 0x5E, 0x5D, 0xC3,        // pop rbx; pop r14; pop rbp; ret
    }, 11);
}

}  // namespace

Result<std::string> FitToHyperV(std::span<std::uint8_t> collection, unsigned processors, unsigned cacheLeaf) {
    try {
        if (processors == 0 || processors > 64) throw Corrupt{L"the number of processors is impossible"};
        Patcher kernel{Reader{collection}};
        std::string missing;
        ReadClocksFromHyperV(kernel);
        NameKnownProcessor(kernel);
        AcceptEveryMaker(kernel, cacheLeaf);
        ForgiveMissingRegisters(kernel, CountProcessors(kernel, processors));
        HideVirtualMachine(kernel);
        AskForShorterNames(kernel);
        RestartAfterPanic(kernel, missing);
        RestartAtAnyTime(kernel, missing);
        StayInsideTheClock(kernel, missing);
        RefuseFileVault(kernel);
        const Writer out{collection};
        for (const Change& change : kernel.changes()) std::ranges::copy(change.bytes, out.Part(change.at, change.bytes.size()).begin());
        return missing;
    } catch (const Corrupt& corrupt) {
        return Fail(Text::Format(IDS_ERR_KERNEL, corrupt.what));
    }
}

}  // namespace WM::Boot
