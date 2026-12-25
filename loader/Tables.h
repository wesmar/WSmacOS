// WSmacOS © 2026 Marek Wesołowski - wesmar
// The tables that describe the virtual machine to macOS: ACPI of the firmware with our changes, and our SMBIOS.
#pragma once
#include "Firmware.h"
#include "boot/StartFile.h"

namespace WM::Boot {

// Renames what Apple's drivers must not find and adds `more`, tables one after the other. Returns the
// address of the first ACPI table (RSDP), 0 when the firmware's tables are not the expected ones.
[[nodiscard]] UINT64 PrepareAcpi(UINT8* more, UINT32 moreBytes, const Rename* renames, UINT64 renameCount);

// Copies the tables to `to` and writes their entry to `entry`.
void WriteSmbios(const UINT8* tables, UINT32 bytes, UINT64 to, UINT64 entry);

}  // namespace WM::Boot
