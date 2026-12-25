// WSmacOS © 2026 Marek Wesołowski - wesmar
// How an installed macOS starts: its boot disk is made anew, so a new version of the program brings a
// new boot loader along, and everything else is taken from the folder and the user's settings.
#pragma once
#include "support/Common.h"
#include "vmm/Machine.h"
#include "vmm/Store.h"

namespace WM::Setup {

// `recovery`: its Recovery instead, until it restarts.
Result<Vmm::Settings> Prepare(const Vmm::Store& store, bool recovery = false);

}  // namespace WM::Setup
