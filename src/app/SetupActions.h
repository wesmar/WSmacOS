// WSmacOS © 2026 Marek Wesołowski - wesmar
// What WSmacOS Setup (WSmacOS.msi) asks WSmacOS.exe to do. Windows Installer runs the first two as LocalSystem: its
// actions in the name of the user get the limited token when Setup was started without elevation. What concerns a
// person then runs as that person, in their session, through the other two.
//
//   WSmacOS.exe msi close                         nothing may run this WSmacOS.exe when its file is replaced or removed:
//                                                 macOS is asked to turn off, windows close. Fails when macOS stays on
//                                                 or is being installed: its power is never cut
//   WSmacOS.exe msi remove <SID> [--all | --ask]  what the user with that SID has of the program; --all: with macOS,
//                                                 --ask: that question is asked here
//   WSmacOS.exe msi close-mine
//   WSmacOS.exe msi remove-mine [--all | --ask]
#pragma once

namespace WM::SetupActions {

// argv[1] is "msi". Returns the exit code of the process.
int Run(int argc, wchar_t** argv);

}  // namespace WM::SetupActions
