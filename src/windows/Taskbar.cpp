// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "windows/Taskbar.h"
#include "apps/Shortcut.h"
#include <ShObjIdl.h>
#include <CommCtrl.h>
#include <shellapi.h>
#include <propkey.h>
#include <propvarutil.h>
#include <wrl/client.h>
#include <format>
#include <utility>

namespace WM::Windows {
namespace {

IconHandle IconOf(const std::filesystem::path& file, int size) {
    IconHandle icon;
    if (!file.empty()) (void)LoadIconWithScaleDown(nullptr, file.c_str(), size, size, icon.put());
    return icon;
}

}  // namespace

Dressed Dress(HWND window, const std::wstring& app, const std::wstring& name, const std::filesystem::path& machine) {
    Dressed dressed{.name = name.empty() ? app : name, .icon = {}, .big = {}, .little = {}};
    std::filesystem::path icon;
    const std::vector<Apps::App> apps = Apps::Known(machine);
    if (const Apps::App* const known = Apps::Find(apps, app)) {
        icon = Apps::IconFile(*known);
        dressed.name = known->name;
        dressed.icon = known->icon;
        const UINT dpi = GetDpiForWindow(window);
        dressed.big = IconOf(icon, GetSystemMetricsForDpi(SM_CXICON, dpi));
        dressed.little = IconOf(icon, GetSystemMetricsForDpi(SM_CXSMICON, dpi));
        SendMessageW(window, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(dressed.big.get()));
        SendMessageW(window, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(dressed.little.get()));
    }
    Microsoft::WRL::ComPtr<IPropertyStore> store;
    if (FAILED(SHGetPropertyStoreForWindow(window, IID_PPV_ARGS(&store)))) return dressed;
    const auto set = [&](const PROPERTYKEY& key, const std::wstring& text) {
        PROPVARIANT value;
        if (FAILED(InitPropVariantFromString(text.c_str(), &value))) return;
        (void)store->SetValue(key, value);
        PropVariantClear(&value);
    };
    set(PKEY_AppUserModel_RelaunchCommand, std::format(L"\"{}\" open-app --start {}", ModulePath(), app));
    set(PKEY_AppUserModel_RelaunchDisplayNameResource, dressed.name);
    if (!icon.empty()) set(PKEY_AppUserModel_RelaunchIconResource, icon.wstring() + L",0");
    set(PKEY_AppUserModel_ID, Apps::TaskbarId(app));  // the last one: with it the taskbar looks at the others
    return dressed;
}

void ShowInTaskbar(HWND window, bool shown) {
    Microsoft::WRL::ComPtr<ITaskbarList> bar;
    if (FAILED(CoCreateInstance(CLSID_TaskbarList, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&bar))) || FAILED(bar->HrInit())) return;
    (void)(shown ? bar->AddTab(window) : bar->DeleteTab(window));
}

}  // namespace WM::Windows
