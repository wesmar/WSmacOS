// WSmacOS © 2026 Marek Wesołowski - wesmar
// The applications of macOS, for Windows: which ones there are, opening them, installing them from files of Windows
// and moving them to the Trash. macOS has to run for all of it (while it starts, they wait), but the list and the icons are kept beside the
// machine, so that they can be shown without it.
#pragma once
#include "support/Common.h"
#include <filesystem>
#include <functional>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace WM::Apps {

struct App {
    std::wstring id;       // com.apple.Safari
    std::wstring name;     // as macOS shows it
    std::wstring version, path;
    std::filesystem::path icon;  // a PNG file of Windows
    bool apple = false;    // a part of macOS, there to stay
};

// Where that is kept, with the icons; `machine`: its folder.
[[nodiscard]] std::filesystem::path FolderOf(const std::filesystem::path& machine);
// As macOS told the last time, sorted by name; `machine`: its folder.
[[nodiscard]] std::vector<App> Known(const std::filesystem::path& machine);
// Asks macOS now and keeps the answer. The icons of a new macOS take seconds to draw, the names do not.
Result<std::vector<App>> Ask(const std::filesystem::path& machine, bool icons = true, std::stop_token stop = {});
// The one with this name or identifier.
[[nodiscard]] const App* Find(const std::vector<App>& apps, std::wstring_view what);

// An application by its identifier or path, or an address of the web: see Guest::CanOpen. No administrator rights
// are needed for this one. Waits until somebody is logged in.
Result<> Open(std::wstring_view what);
// The same for an application by its identifier, whose windows become windows of Windows.
Result<> OpenApart(std::wstring_view app);
Result<> ShowInFinder(const App& app);
Result<> MoveToTrash(const App& app);

// Disk images, installer packages, archives with applications. Install takes others as well: macOS opens them.
inline constexpr wchar_t kInstallable[] = L"*.dmg;*.pkg;*.mpkg;*.zip;*.iso;*.cdr;*.tar;*.tgz;*.tbz;*.txz;*.gz;*.bz2;*.xz;*.7z;*.rar";

enum class Step { Sending, Checking, Installing };
struct Installed {
    std::vector<std::wstring> names;  // of the applications; none after a package
    bool opened = false;              // instead: macOS shows the file to the person, who goes on there
};
struct InstallHooks {
    std::function<void(Step step, double part)> progress;  // of 1; below 0: not known
    // macOS does not trust the file; `signer` may be empty. True: install it all the same.
    std::function<bool(const std::wstring& signer)> trust;
};
Result<Installed> Install(const std::filesystem::path& file, const InstallHooks& hooks, std::stop_token stop = {});

}  // namespace WM::Apps
