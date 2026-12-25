// WSmacOS © 2026 Marek Wesołowski - wesmar
// What this computer offers for a macOS virtual machine.
#pragma once
#include "gpu/Cards.h"
#include "support/Common.h"
#include <string>
#include <vector>

namespace WM::Vmm {

struct Capability {
    Level level;  // Error: macOS cannot run here
    std::wstring name, detail;
};

struct Examined {
    std::vector<Capability> capabilities;
    std::vector<Gpu::Card> cards;
};

Examined Examine();

}  // namespace WM::Vmm
