// WSmacOS © 2026 Marek Wesołowski - wesmar
// The window with the picture of macOS. The graphics library makes it, in the process of the machine; it is there as
// long as macOS runs, also while nobody sees it.
#pragma once
#include <Windows.h>

namespace WM::Vmm {

// nullptr: the process has none (yet).
HWND FindPicture(DWORD process);
// Whether somebody can see it now: at least half of it, apart from what the caller itself has in front of it.
bool PictureSeen(DWORD process);
// To the front, from wherever it is; false: there is none.
bool ShowPicture(DWORD process);
// It goes, macOS runs on.
bool HidePicture(DWORD process);
// It covers its monitor, or gets its place back, as with Alt+Enter; it comes to the front. False: there is none.
bool FillScreen(DWORD process);
bool FillsScreen(DWORD process);
// Where it was, without taking the keyboard.
bool ReturnPicture(DWORD process);

}  // namespace WM::Vmm
