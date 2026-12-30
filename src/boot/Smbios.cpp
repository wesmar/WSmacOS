// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "boot/Smbios.h"
#include <Windows.h>
#include <algorithm>
#include <initializer_list>

#pragma comment(lib, "advapi32.lib")

namespace WM::Boot {
namespace {

constexpr std::string_view kMaker = "WSmacOS";
constexpr std::uint16_t kNone = 0xFFFF;

enum : std::uint16_t {
    kFirmware = 1,
    kSystem,
    kMainBoard,
    kCase,
    kProcessor,
    kMemoryArray,
    kMemoryRange,
    kMemoryModule,
    kModuleRange,
    kStatus,
    kAppleProcessor,
    kAppleFeatures,
    kApplePlatform,
    kEnd
};

// One table: a head, fields, and the texts that some of the fields count from 1 on.
class Table {
public:
    Table(std::uint8_t type, std::uint16_t handle) : m_bytes{type, 0} { Put(handle); }
    template <class T>
    Table& Put(T value) {
        const auto* first = reinterpret_cast<const std::uint8_t*>(&value);
        m_bytes.insert(m_bytes.end(), first, first + sizeof(T));
        return *this;
    }
    Table& Bytes(std::initializer_list<std::uint8_t> bytes) {
        m_bytes.insert(m_bytes.end(), bytes);
        return *this;
    }
    Table& Skip(std::size_t bytes) {
        m_bytes.resize(m_bytes.size() + bytes);
        return *this;
    }
    Table& Text(std::string_view text) {
        m_texts.append(text).push_back('\0');
        return Put(++m_count);
    }
    void AddTo(std::vector<std::uint8_t>& all) {
        m_bytes[1] = static_cast<std::uint8_t>(m_bytes.size());
        all.insert(all.end(), m_bytes.begin(), m_bytes.end());
        all.insert(all.end(), m_texts.begin(), m_texts.end());
        all.insert(all.end(), m_count ? 1 : 2, std::uint8_t{0});
    }

private:
    std::vector<std::uint8_t> m_bytes;
    std::string m_texts;
    std::uint8_t m_count = 0;
};

struct Chip {
    std::string name;
    std::uint16_t megahertz = 0;
};

Chip ThisProcessor() {
    constexpr char kKey[] = R"(HARDWARE\DESCRIPTION\System\CentralProcessor\0)";
    char name[64]{};
    DWORD bytes = sizeof(name), megahertz = 0;
    RegGetValueA(HKEY_LOCAL_MACHINE, kKey, "ProcessorNameString", RRF_RT_REG_SZ, nullptr, name, &bytes);
    bytes = sizeof(megahertz);
    RegGetValueA(HKEY_LOCAL_MACHINE, kKey, "~MHz", RRF_RT_REG_DWORD, nullptr, &megahertz, &bytes);
    std::string text(name);
    while (text.ends_with(' ')) text.pop_back();
    return {text.empty() ? "Processor" : text, static_cast<std::uint16_t>(megahertz)};
}

}  // namespace

std::vector<std::uint8_t> DescribeMac(const Mac& mac, std::uint64_t memory, std::uint32_t processors) {
    std::vector<std::uint8_t> all;
    const Chip chip = ThisProcessor();
    const auto cores = static_cast<std::uint16_t>(processors), few = static_cast<std::uint16_t>(std::min(processors, 255u));
    const auto kilobytes = static_cast<std::uint32_t>(memory >> 10), megabytes = static_cast<std::uint32_t>(memory >> 20);

    // The version is the one of a Mac that needs no update of its firmware.
    Table(0, kFirmware)
        .Text(kMaker)
        .Text("2094.80.5.0.0")
        .Put(std::uint16_t{0})
        .Text("01/21/2026")
        .Bytes({0})
        .Put(std::uint64_t{0x1009'8208})
        .Bytes({0x01, 0x1C, 4, 1, 0xFF, 0xFF, 0, 0})
        .AddTo(all);
    Table(1, kSystem).Text(kMaker).Text(kModel).Text("1.0").Text(mac.serial).Put(mac.identity).Bytes({6, 0}).Text("iMac").AddTo(all);
    Table(2, kMainBoard).Text(kMaker).Text(kBoard).Text(kModel).Text(mac.boardSerial).Bytes({0, 1, 0}).Put(std::uint16_t{kCase}).Bytes({10, 0}).AddTo(all);
    Table(3, kCase).Text(kMaker).Bytes({13}).Text(kBoard).Text(mac.serial).Bytes({0, 3, 3, 3, 2}).Skip(9).AddTo(all);

    constexpr std::uint16_t kBusClock = 200, kFamilyInTheOtherField = 0xFE, kCore = 0x306;
    Table(4, kProcessor)
        .Text("Hyper-V")
        .Bytes({3, kFamilyInTheOtherField})
        .Text("Intel(R) Corporation")
        .Skip(8)
        .Text(chip.name)
        .Bytes({0x8A})
        .Put(kBusClock)
        .Put(chip.megahertz)
        .Put(chip.megahertz)
        .Bytes({0x41, 6})
        .Put(kNone)
        .Put(kNone)
        .Put(kNone)
        .Bytes({0, 0, 0})
        .Bytes({static_cast<std::uint8_t>(few), static_cast<std::uint8_t>(few), static_cast<std::uint8_t>(few)})
        .Put(std::uint16_t{0xEC})
        .Put(kCore)
        .Put(cores)
        .Put(cores)
        .Put(cores)
        .Skip(3)
        .AddTo(all);

    // One module of memory that is as large as all of it.
    constexpr std::uint32_t kLarge = 0x7FFF;  // the size is in the longer field
    Table(16, kMemoryArray).Bytes({3, 3, 3}).Put(std::uint32_t{0x8000'0000}).Put(kNone).Put(std::uint16_t{1}).Put(memory).AddTo(all);
    Table(19, kMemoryRange).Put(std::uint32_t{0}).Put(kilobytes - 1).Put(std::uint16_t{kMemoryArray}).Bytes({1}).Skip(16).AddTo(all);
    Table(17, kMemoryModule)
        .Put(std::uint16_t{kMemoryArray})
        .Put(kNone)
        .Put(kNone)
        .Put(kNone)
        .Put(static_cast<std::uint16_t>(std::min(megabytes, kLarge)))
        .Bytes({2, 0})
        .Text("M0001")
        .Text("None")
        .Bytes({2, 4, 0, 0, 0})
        .Text("Microsoft Corporation")
        .Text("None")
        .Text("None")
        .Text("None")
        .Bytes({0})
        .Put(megabytes < kLarge ? 0u : megabytes)
        .Skip(68)
        .AddTo(all);
    Table(20, kModuleRange)
        .Put(std::uint32_t{0})
        .Put(kilobytes - 1)
        .Put(std::uint16_t{kMemoryModule})
        .Put(std::uint16_t{kMemoryRange})
        .Bytes({0xFF, 0, 0})
        .Skip(16)
        .AddTo(all);
    Table(32, kStatus).Skip(7).AddTo(all);

    // Apple's own ones.
    Table(131, kAppleProcessor).Put(std::uint16_t{0x605}).Skip(2).AddTo(all);
    Table(128, kAppleFeatures).Skip(4).Put(static_cast<std::uint32_t>(kFeatures)).Put(static_cast<std::uint32_t>(kKnownFeatures)).Skip(72)
        .Put(static_cast<std::uint32_t>(kFeatures >> 32)).Put(static_cast<std::uint32_t>(kKnownFeatures >> 32)).AddTo(all);
    Table(133, kApplePlatform).Put(std::uint64_t{0x20}).AddTo(all);
    Table(127, kEnd).AddTo(all);
    return all;
}

}  // namespace WM::Boot
