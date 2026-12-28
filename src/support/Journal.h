// WSmacOS © 2026 Marek Wesołowski - wesmar
// The log of a run, in a file of its own: for faults on computers that are not at hand. It holds what the run says, what
// the graphics library writes to the standard error, and where this process fell over if it did. There is one for a
// process at most; without Open() the rest does nothing.
#pragma once
#include <Windows.h>
#include <filesystem>
#include <string_view>
#include <vector>

namespace WM::Journal {

// `what` names the run, "start". Older files that are not worth their room any more go first.
void Open(std::wstring_view what);
void Write(std::wstring_view line);
// The run came to a good end. The last ones that did not are kept longer than the others.
void Close();
// From now on a fault inside the driver of a graphics card, as some have while they are reset, stops only the thread it happened
// on, for good, and sets `lost`. Any other fault ends the process, and with it the power of macOS.
void Survive(HANDLE lost);

[[nodiscard]] std::filesystem::path Folder();
[[nodiscard]] std::vector<std::filesystem::path> Files();  // the newest first

}  // namespace WM::Journal
