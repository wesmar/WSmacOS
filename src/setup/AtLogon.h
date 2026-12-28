// WSmacOS © 2026 Marek Wesołowski - wesmar
// macOS starts by itself when the person logs in to Windows, in the background, so that its programs open at once. A task of
// Windows does that: a virtual machine needs the rights of an administrator, and a task has them without a question at each login.
#pragma once
#include "support/Common.h"

namespace WM::Setup::AtLogon {

// What the task runs: WSmacOS.exe start --in-background. The window stays hidden, the icon is in the notification area.
inline constexpr wchar_t kStart[] = L"start", kOption[] = L"--in-background";

bool Possible();  // the program lies where only an administrator can change it: the task gives it its rights
bool On();        // also when the person has changed it in Windows
Result<> Set(bool on);
void ForgetAll();  // of every person, when the program is removed

}  // namespace WM::Setup::AtLogon
