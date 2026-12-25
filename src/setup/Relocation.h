// WSmacOS © 2026 Marek Wesołowski - wesmar
// macOS in another folder, or on another drive.
#pragma once
#include "support/Common.h"
#include "vmm/Machine.h"
#include "vmm/Store.h"
#include <filesystem>
#include <functional>

namespace WM::Setup {

// Why macOS cannot go there; nothing: it can.
Result<> CanMove(const std::filesystem::path& from, const std::filesystem::path& to);

// Takes macOS, which must be off, from the folder of `store` to another one. On the same drive that is done at once.
// Otherwise it copies, and only when the copy is complete and written `store` names the new folder and the old files
// are deleted: whatever happens on the way, there is always one whole macOS, and the settings know where.
// `told`: how much is done, 0 to 1. A request to turn off or to cut ends the copying, and nothing has changed then.
Result<> Move(Vmm::Store& store, const std::filesystem::path& to, const std::function<void(double)>& told, const Vmm::Requests& requests);

}  // namespace WM::Setup
