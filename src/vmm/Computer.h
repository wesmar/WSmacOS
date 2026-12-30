// WSmacOS © 2026 Marek Wesołowski - wesmar
// What kind of computer this is: for the window, the logs and the report. The lines are in English and hold nothing that
// tells whose computer it is.
#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace WM::Vmm {

[[nodiscard]] std::array<int, 4> Cpuid(unsigned leaf, unsigned sub = 0);
[[nodiscard]] unsigned CacheLeaf();  // of CPUID, that describes the caches of this processor
[[nodiscard]] std::wstring ProcessorName();
[[nodiscard]] unsigned long WindowsBuild();
[[nodiscard]] std::wstring WindowsName();  // "Windows 11 Pro 26H2 (26300.10075)"

// Network adapters that claim every address there is, "Topaz Loopback": Windows then has none left for virtual machines.
[[nodiscard]] std::vector<std::wstring> GreedyAdapters();

// The adapter that Windows has on the network of macOS, when it does not take large sends: then macOS sends to Windows several
// times slower than it could. Empty: it takes them, or is not there yet.
[[nodiscard]] std::wstring SlowAdapter();

// How much memory Windows can still hold in place, 0 when it does not say. Every read and write of any program takes a
// little of it for a moment, and fails with "Insufficient quota" (1453) when there is none.
[[nodiscard]] std::uint64_t LockableMb();

// Windows, processor, memory, graphics drivers: takes no time, so every log begins with it.
[[nodiscard]] std::vector<std::wstring> Facts();
// What else has kept virtual machines from starting: services, protections, network, the drive of `folder`.
[[nodiscard]] std::vector<std::wstring> Details(const std::wstring& folder);

}  // namespace WM::Vmm
