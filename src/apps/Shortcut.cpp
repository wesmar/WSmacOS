// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "apps/Shortcut.h"
#include "apps/IconFile.h"
#include "support/Settings.h"
#include <ShlObj.h>
#include <propkey.h>
#include <propvarutil.h>
#include <wrl/client.h>
#include <algorithm>
#include <functional>
#include <iterator>
#include <map>
#include <vector>

#pragma comment(lib, "propsys.lib")

namespace WM::Apps {
namespace {

namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;

constexpr std::wstring_view kOpen = L"open-app --start ";
constexpr wchar_t kInStart[] = L"AppsInStart", kIconUri[] = L"IconUri";
constexpr std::wstring_view kIds = L"WSmacOS.App.";
const std::wstring kIdFolder = L"Software\\Classes\\AppUserModelId\\";
constexpr std::wstring_view kOfTheDesktop[]{
    L"com.apple.apps.launcher", L"com.apple.launchpad.launcher", L"com.apple.exposelauncher"};  // they have no window, only the desktop of macOS shows them

// The name as a file of Windows may have it.
std::wstring FileName(std::wstring name) {
    std::ranges::replace_if(name, [](wchar_t c) { return c < L' ' || std::wstring_view(L"\\/:*?\"<>|").contains(c); }, L'-');
    return name;
}

fs::path StartFolder() {
    const fs::path programs = KnownFolder(FOLDERID_Programs);
    return programs.empty() ? programs : programs / L"macOS";
}

using VisitFn = std::function<void(const fs::path& file, IShellLinkW& link, IPersistFile& saved)>;

bool SamePath(const fs::path& a, const fs::path& b) { return _wcsicmp(a.c_str(), b.c_str()) == 0; }

// Those that open an application of macOS with this program, or `anywhere` with one of its name: somebody may have moved it.
void OnEach(const std::vector<fs::path>& files, const VisitFn& visit, bool anywhere = false) {
    for (const fs::path& file : files) {
        ComPtr<IShellLinkW> link;
        ComPtr<IPersistFile> saved;
        wchar_t program[1024]{}, arguments[INFOTIPSIZE]{};
        if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) || FAILED(link.As(&saved)) ||
            FAILED(saved->Load(file.c_str(), STGM_READWRITE)) || link->GetPath(program, static_cast<int>(std::size(program)), nullptr, 0) != S_OK ||
            FAILED(link->GetArguments(arguments, static_cast<int>(std::size(arguments)))))
            continue;
        const fs::path self = ModulePath();
        if ((SamePath(program, self) || (anywhere && SamePath(fs::path(program).filename(), self.filename()))) &&
            std::wstring_view(arguments).starts_with(kOpen))
            visit(file, *link.Get(), *saved.Get());
    }
}

// Those of ours: on the desktop, in the Start menu and pinned to the taskbar.
void OnEach(const VisitFn& visit) {
    std::error_code ignored;
    std::vector<fs::path> files;
    const auto take = [&](const fs::path& file) {
        if (SamePath(file.extension(), L".lnk")) files.push_back(file);
    };
    for (const auto& item : fs::directory_iterator(KnownFolder(FOLDERID_Desktop), ignored)) take(item.path());
    for (const fs::path& folder : {KnownFolder(FOLDERID_Programs), KnownFolder(FOLDERID_UserPinned)}) {
        if (folder.empty()) continue;
        fs::recursive_directory_iterator item(folder, fs::directory_options::skip_permission_denied, ignored);
        for (; !ignored && item != fs::recursive_directory_iterator(); item.increment(ignored)) take(item->path());
    }
    OnEach(files, visit);
}

void Delete(const fs::path& file) {
    std::error_code ignored;
    if (fs::remove(file, ignored)) SHChangeNotify(SHCNE_DELETE, SHCNF_PATHW, file.c_str(), nullptr);
}

void DeleteStartFolder() {  // unless something else is in it
    const fs::path folder = StartFolder();
    if (!folder.empty() && RemoveDirectoryW(folder.c_str())) SHChangeNotify(SHCNE_RMDIR, SHCNF_PATHW, folder.c_str(), nullptr);
}

// What Introduce has left: the key that holds them, and the name of each.
void OnEachIdentity(const std::function<void(HKEY, const wchar_t*)>& visit) {
    RegKey ids;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kIdFolder.c_str(), 0, KEY_READ | KEY_WRITE | DELETE, ids.put()) != ERROR_SUCCESS) return;
    std::vector<std::wstring> names;
    wchar_t name[256];
    for (DWORD i = 0, size = std::size(name); RegEnumKeyExW(ids.get(), i, name, &size, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
         ++i, size = std::size(name))
        if (std::wstring_view(name).starts_with(kIds)) names.emplace_back(name);
    for (const std::wstring& one : names) visit(ids.get(), one.c_str());
}

Result<> Make(const App& app, const fs::path& file) {
    const fs::path icon = IconFile(app);
    const std::wstring program = ModulePath(), arguments = std::wstring(kOpen) + app.id;
    ComPtr<IShellLinkW> link;
    ComPtr<IPersistFile> saved;
    HRESULT result = CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link));
    if (SUCCEEDED(result)) result = link->SetPath(program.c_str());
    if (SUCCEEDED(result)) result = link->SetArguments(arguments.c_str());
    if (SUCCEEDED(result)) result = link->SetShowCmd(SW_SHOWMINNOACTIVE);  // a Windows older than 11 24H2 opens a console for it
    if (SUCCEEDED(result) && !icon.empty()) result = link->SetIconLocation(icon.c_str(), 0);
    if (ComPtr<IPropertyStore> store; SUCCEEDED(result) && SUCCEEDED(link.As(&store))) {
        PROPVARIANT id;
        if (SUCCEEDED(InitPropVariantFromString(TaskbarId(app.id).c_str(), &id))) {
            if (SUCCEEDED(store->SetValue(PKEY_AppUserModel_ID, id))) (void)store->Commit();
            PropVariantClear(&id);
        }
    }
    if (SUCCEEDED(result)) result = link.As(&saved);
    std::error_code ignored;
    const bool there = fs::exists(file, ignored);
    if (SUCCEEDED(result)) result = saved->Save(file.c_str(), TRUE);
    if (SUCCEEDED(result)) SHChangeNotify(there ? SHCNE_UPDATEITEM : SHCNE_CREATE, SHCNF_PATHW, file.c_str(), nullptr);
    return SUCCEEDED(result) ? Result<>{} : Fail(ErrorText(file.wstring(), static_cast<unsigned long>(result)));
}

}  // namespace

fs::path IconFile(const App& app) {
    fs::path icon = fs::path(app.icon).replace_extension(L"ico");
    std::error_code ignored;
    const auto made = fs::last_write_time(icon, ignored);
    const bool there = !ignored && made >= fs::last_write_time(app.icon, ignored) && !ignored;
    return there || (!app.icon.empty() && WriteIcon(app.icon, icon)) ? icon : fs::path();
}

std::wstring TaskbarId(std::wstring_view app) { return std::wstring(kIds).append(app); }

std::wstring Introduce(const App& app) {
    const std::wstring id = TaskbarId(app.id), key = kIdFolder + id, icon = app.icon.wstring();
    const auto say = [&](const wchar_t* name, const std::wstring& value) {
        RegSetKeyValueW(HKEY_CURRENT_USER, key.c_str(), name, REG_SZ, value.c_str(), static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
    };
    say(L"DisplayName", app.name);
    say(L"IconBackgroundColor", L"00000000");  // the icons of macOS bring their own shape
    if (!icon.empty()) say(kIconUri, icon);
    return id;
}

Result<> MakeShortcut(const App& app) { return Make(app, KnownFolder(FOLDERID_Desktop) / (FileName(app.name) + L".lnk")); }

bool InStart() { return Settings::ReadDword(kInStart, 1) != 0; }

void SetInStart(bool wanted) { Settings::WriteDword(kInStart, wanted ? 1 : 0); }

void ListInStart(const std::vector<App>& apps) {
    if (!Settings::Trial().empty()) return;
    const fs::path folder = StartFolder();
    if (folder.empty()) return;
    std::map<std::wstring, std::pair<fs::path, const App*>> wanted;  // by the name of the file in small letters, as Windows compares them
    const auto lower = [](std::wstring name) { CharLowerBuffW(name.data(), static_cast<DWORD>(name.size())); return name; };
    if (InStart())
        for (const App& app : apps) {
            if (std::ranges::contains(kOfTheDesktop, std::wstring_view(app.id))) continue;
            // Windows may have a calculator, or the same browser, of its own.
            for (const std::wstring& of : {std::wstring(L"macOS"), app.id})
                if (const std::wstring name = FileName(std::format(L"{} ({})", app.name, of)) + L".lnk";
                    wanted.try_emplace(lower(name), folder / name, &app).second)
                    break;
        }
    std::error_code ignored;
    std::vector<fs::path> files, gone;
    for (const auto& item : fs::directory_iterator(folder, ignored)) files.push_back(item.path());
    OnEach(files, [&](const fs::path& file, IShellLinkW& link, IPersistFile&) {
        const auto found = wanted.find(lower(file.filename().wstring()));
        if (found == wanted.end()) return gone.push_back(file);
        wchar_t program[1024]{}, arguments[INFOTIPSIZE]{}, icon[1024]{};
        int index = 0;
        const bool same = SUCCEEDED(link.GetPath(program, static_cast<int>(std::size(program)), nullptr, 0)) && SamePath(program, ModulePath()) &&
                          SUCCEEDED(link.GetArguments(arguments, static_cast<int>(std::size(arguments)))) &&
                          std::wstring(kOpen) + found->second.second->id == arguments &&
                          SUCCEEDED(link.GetIconLocation(icon, static_cast<int>(std::size(icon)), &index)) && IconFile(*found->second.second) == icon;
        if (same) wanted.erase(found);
    }, true);
    std::ranges::for_each(gone, Delete);
    if (!wanted.empty()) fs::create_directories(folder, ignored);
    for (const auto& [name, entry] : wanted) (void)Make(*entry.second, entry.first);
    if (!InStart()) DeleteStartFolder();
}

void RemoveShortcuts() {
    OnEach([](const fs::path& file, IShellLinkW&, IPersistFile&) { Delete(file); });
    DeleteStartFolder();
    OnEachIdentity([](HKEY ids, const wchar_t* name) { RegDeleteTreeW(ids, name); });
}

void RepointShortcuts(const fs::path& from, const fs::path& to) {
    const auto moved = [&](const wchar_t* icon) {
        const fs::path inside = fs::path(icon).lexically_relative(from);
        return inside.empty() || *inside.begin() == L".." ? fs::path() : to / inside;
    };
    OnEach([&](const fs::path& file, IShellLinkW& link, IPersistFile& saved) {
        wchar_t icon[1024]{};
        int index = 0;
        if (FAILED(link.GetIconLocation(icon, static_cast<int>(std::size(icon)), &index)) || !icon[0]) return;
        if (const fs::path now = moved(icon); !now.empty() && SUCCEEDED(link.SetIconLocation(now.c_str(), index)) && SUCCEEDED(saved.Save(file.c_str(), TRUE)))
            SHChangeNotify(SHCNE_UPDATEITEM, SHCNF_PATHW, file.c_str(), nullptr);
    });
    // The notifications that Windows still keeps.
    OnEachIdentity([&](HKEY ids, const wchar_t* name) {
        wchar_t icon[1024]{};
        DWORD size = sizeof icon;
        if (RegGetValueW(ids, name, kIconUri, RRF_RT_REG_SZ, nullptr, icon, &size) != ERROR_SUCCESS) return;
        if (const std::wstring now = moved(icon).wstring(); !now.empty())
            RegSetKeyValueW(ids, name, kIconUri, REG_SZ, now.c_str(), static_cast<DWORD>((now.size() + 1) * sizeof(wchar_t)));
    });
}

}  // namespace WM::Apps
