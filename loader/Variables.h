// WSmacOS © 2026 Marek Wesołowski - wesmar
// The variables of the firmware (NVRAM) by which macOS talks to the boot loader of a Mac.
#pragma once
#include "Firmware.h"
#include "boot/StartFile.h"

namespace WM::Boot {

// For this start only: the firmware forgets them when the machine turns off.
void SetVariables(const Variable* all, UINT32 count);

// Whether macOS wants something else than this start file is for: an update of itself, Recovery or another
// system. WSmacOS.exe reads in the report what it is, and makes the start file for it. What is wanted only
// once is taken back here.
[[nodiscard]] bool OtherStartWanted(const StartFile& head, Report& report);

// What the user may have changed with csrutil and nvram.
void ReadPreferences(KernelArguments& arguments);

}  // namespace WM::Boot
