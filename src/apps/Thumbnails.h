// WSmacOS © 2026 Marek Wesołowski - wesmar
// Explorer shows the software for macOS with its own icon, and documents of Pages, Numbers and Keynote with their first page:
// WSmacOSThumb.dll next to this program, registered for this user only. A kind of file that has another one keeps that.
#pragma once

namespace WM::Apps {

// True without the library too: there is nothing to register then.
[[nodiscard]] bool ShowsPictures();
void ShowPictures(bool show);
// The process in which Windows holds the library ends, so that the file can be replaced; Explorer starts a new one when it needs it.
void LetGoOfPictures();

}  // namespace WM::Apps
