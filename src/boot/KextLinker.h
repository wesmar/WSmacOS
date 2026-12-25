// WSmacOS © 2026 Marek Wesołowski - wesmar
// Links one kext against the kernel and the kexts it needs, for a fixed address in the kernel collection.
// macOS did this itself until version 10.15; from 11 on only what is in a collection runs early enough.
#pragma once
#include "boot/MachO.h"
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace WM::Boot {

// What can be linked against: the names of one image and the pointers in its tables of virtual functions.
class Module {
public:
    virtual ~Module() = default;
    [[nodiscard]] std::uint64_t Find(std::string_view name) const {  // 0: not there
        const auto found = m_names.find(name);
        return found == m_names.end() ? 0 : found->second;
    }
    [[nodiscard]] std::string_view NameOf(std::uint64_t address) const;  // slow: for messages and rare checks
    [[nodiscard]] std::uint64_t EndOf(std::uint64_t address) const;  // where the next name begins
    // The pointer stored at `address`, 0 when none is.
    [[nodiscard]] virtual std::uint64_t PointerAt(std::uint64_t address) const = 0;

protected:
    std::unordered_map<std::string_view, std::uint64_t> m_names;
};

class LinkedKext final : public Module {
public:
    // Lays the kext out at `address`, which is `offset` in the file of the collection. `needed`: the kernel first.
    // Throws MachO::Corrupt when it cannot be linked.
    LinkedKext(MachO::Reader program, std::uint64_t address, std::uint32_t offset, const std::vector<const Module*>& needed);

    // The bytes it takes in the collection, in whole pages.
    [[nodiscard]] static std::uint32_t SizeOf(MachO::Reader program);

    [[nodiscard]] std::uint64_t PointerAt(std::uint64_t address) const override;
    [[nodiscard]] std::uint64_t address() const noexcept { return m_address; }
    [[nodiscard]] std::uint32_t offset() const noexcept { return m_offset; }
    [[nodiscard]] std::uint64_t kmod() const noexcept { return m_kmod; }  // the address of its kmod_info
    [[nodiscard]] const std::vector<std::uint8_t>& image() const noexcept { return m_image; }  // whole pages
    // Where the image holds pointers (from its start) and what they point to. The image itself has 0 there.
    [[nodiscard]] const std::map<std::uint32_t, std::uint64_t>& pointers() const noexcept { return m_pointers; }

private:
    using Table = std::vector<std::uint64_t>;  // the functions of a class, in order

    void LayOut(MachO::Reader program);
    void ReadSymbols(const std::vector<const Module*>& needed);
    void TakeRelocations();
    const Table& FunctionsOf(std::string_view name, const std::vector<const Module*>& needed, int depth);
    Table Inherit(std::uint64_t own, const Table& above, std::string_view name, const std::vector<const Module*>& needed);
    void Bind();
    void Finish();
    [[nodiscard]] std::string_view SuperName(std::uint32_t place) const;

    std::uint64_t m_address, m_kmod = 0;
    std::uint32_t m_offset;
    std::vector<std::uint8_t> m_image;
    std::uint64_t m_linkData = 0, m_symbolTable = 0, m_dynamicSymbols = 0;  // offsets of commands in the image
    std::vector<MachO::Symbol> m_symbols;
    std::vector<std::string_view> m_symbolNames;
    std::vector<std::uint64_t> m_targets;                        // of every symbol; 0: found nowhere
    std::vector<std::uint8_t> m_strings;
    std::vector<MachO::Relocation> m_relocations, m_branches;
    std::unordered_map<std::uint32_t, std::uint32_t> m_external;  // place of a pointer -> symbol
    std::map<std::uint32_t, std::uint64_t> m_pointers;
    std::unordered_map<std::uint32_t, std::uint64_t> m_inherited;  // places that get another function than their symbol
    std::unordered_map<std::string_view, std::uint32_t> m_classes;  // where the kext keeps the pointer to the class above
    std::map<std::string, Table, std::less<>> m_tables;
};

}  // namespace WM::Boot
