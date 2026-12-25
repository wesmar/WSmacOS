// WSmacOS © 2026 Marek Wesołowski - wesmar
// What makes one virtual Mac different from all others: made once, by chance, on this computer. The
// serial numbers have a form that Apple gives to no Mac.
#pragma once
#include "support/Common.h"
#include <filesystem>
#include <string>

namespace WM::Setup {

struct Identity {
    std::wstring serial, board, uuid;  // serial number, that of the main board, hardware UUID
    std::wstring mac;                  // of the network adapter: 00-15-5D-01-02-03

    // From this file; when there is none, a new one that is written there.
    static Result<Identity> Of(const std::filesystem::path& file);
};

}  // namespace WM::Setup
