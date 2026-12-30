// WSmacOS © 2026 Marek Wesołowski - wesmar
// What makes one virtual Mac different from all others: made once, by chance, on this computer. The
// serial numbers have a form that Apple gives to no Mac. Whoever has a Mac may give it the numbers of that one instead
// ("WSmacOS.exe identity"); nothing here makes up numbers that could be those of somebody else.
#pragma once
#include "support/Common.h"
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace WM::Setup {

// Names and values, see Identity::Put.
using Numbers = std::vector<std::pair<std::wstring, std::wstring>>;

struct Identity {
    std::wstring serial, board, uuid;  // serial number, that of the main board, hardware UUID
    std::wstring mac;                  // of the network adapter: 00-15-5D-01-02-03

    // From this file; when there is none, a new one that is written there.
    static Result<Identity> Of(const std::filesystem::path& file);
    Result<> Save(const std::filesystem::path& file) const;
    // One of them, "serial", "board", "uuid" or "mac", as a person writes it. The UUID may be the "system-id" as `ioreg` of a Mac
    // prints it, <32 digits>. The "Hardware UUID" of System Information is another one, which macOS computes from it. false: that has not the form of one, and nothing is changed.
    bool Put(std::wstring_view name, std::wstring value);
};

}  // namespace WM::Setup
