// WSmacOS © 2026 Marek Wesołowski - wesmar
// A double click in Windows on a disk image or an installer package of macOS installs it there: this program is
// registered for .dmg and .pkg, for this user only. Another program that has them keeps them, and this one
// stands under "Open with". The pictures of such files belong to it, see apps/Thumbnails.h.
#pragma once
#include "support/Common.h"

namespace WM::Apps {

[[nodiscard]] bool TakesFiles();
Result<> TakeFiles(bool take);
// Without a decision for the next time.
void ForgetFiles();
// Unless the person has decided already; the same program at another place is corrected.
void TakeFilesAtFirst();

}  // namespace WM::Apps
