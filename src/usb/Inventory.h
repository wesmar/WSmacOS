// WSmacOS © 2026 Marek Wesołowski - wesmar
// The USB devices of this computer that macOS can have, and who has them.
#pragma once
#include "support/Common.h"
#include <Windows.h>
#include <string>
#include <string_view>
#include <vector>

namespace WM::Usb {

struct Found {
    enum class Kind {
        Key,     // a security key: Windows can use it too
        Serial,  // a serial port: the first one to open it has it
        Whole,   // the device itself; Windows gives it up
    };
    Kind kind;
    std::wstring id;    // the name of Windows for it, in this socket
    std::wstring name;  // as it calls itself
    std::wstring path;  // to open; empty while Windows has it
    UINT16 vendor, product;
    bool storage = false;
};

// Those plugged in, but for hubs, keyboards and mice, and what has a bridge of its own: cameras, readers
// for cards, sound. `inside`: also those that cannot be pulled out.
std::vector<Found> Inventory(bool inside = false);

// Takes a device from its driver, and gives it back. Both take a second or more, for administrators.
Result<> Take(const std::wstring& id);
Result<> Return(const std::wstring& id);
// Gives back what was taken, but for `kept`: after a machine that ended without doing so.
void ReturnOthers(const std::vector<std::wstring>& kept);

}  // namespace WM::Usb
