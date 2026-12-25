// WSmacOS © 2026 Marek Wesołowski - wesmar
// Reads a kernel collection: the kernel and Apple's kexts in one file, all linked to each other.
#pragma once
#include "boot/KextLinker.h"
#include "boot/MachO.h"
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace WM::Boot {

inline constexpr std::string_view kKernel = "com.apple.kernel";

struct Known {  // a segment, and where its command is
    MachO::Segment segment;
    std::uint64_t at;
};

class Collection {
public:
    explicit Collection(MachO::Reader file);  // throws MachO::Corrupt, like everything here
    Collection(const Collection&) = delete;
    Collection& operator=(const Collection&) = delete;

    [[nodiscard]] const Module* Find(std::string_view id);  // null: not in this collection
    [[nodiscard]] const Known& segment(std::string_view name) const;
    [[nodiscard]] std::span<const Known> segments() const noexcept { return m_segments; }
    [[nodiscard]] const MachO::LinkData& fixups() const noexcept { return m_fixups; }
    [[nodiscard]] std::uint64_t kernel() const { return m_entries.find(kKernel)->second; }  // the offset of its header

private:
    MachO::Reader m_file;
    std::vector<Known> m_segments;
    MachO::LinkData m_fixups{};
    std::map<std::string, std::uint64_t, std::less<>> m_entries;
    std::map<std::string, std::unique_ptr<Module>, std::less<>> m_modules;
};

// The offset in the file of what lies at `address`.
[[nodiscard]] std::uint64_t OffsetOf(std::span<const Known> segments, std::uint64_t address);

}  // namespace WM::Boot
