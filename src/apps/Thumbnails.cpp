// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "apps/Thumbnails.h"
#include "support/Common.h"
#include "support/Handle.h"
#include <Windows.h>
#include <RestartManager.h>
#include <filesystem>
#include <iterator>
#include <string>
#include <vector>

#pragma comment(lib, "rstrtmgr.lib")

namespace WM::Apps {
namespace {

constexpr wchar_t kClass[] = L"{8E5A4B1C-6D27-4F93-B0A8-3C71D95E2F46}";  // as in thumbnail/Provider.cpp; never change it
constexpr wchar_t kName[] = L"WSmacOS thumbnails of files for macOS";
constexpr wchar_t kClasses[] = L"Software\\Classes\\", kThumbnails[] = L"\\ShellEx\\{E357FCCD-A995-4576-B01F-234630154E96}";
constexpr const wchar_t* kKinds[]{L".dmg", L".pkg", L".mpkg", L".icns", L".pages", L".numbers", L".key"};

std::filesystem::path Library() { return std::filesystem::path(ModulePath()).replace_filename(L"WSmacOSThumb.dll"); }
std::wstring ServerKey() { return std::wstring(kClasses) + L"CLSID\\" + kClass + L"\\InprocServer32"; }

std::wstring Default(HKEY root, const std::wstring& key) {
    wchar_t text[1024]{};
    DWORD size = sizeof text;
    return RegGetValueW(root, key.c_str(), nullptr, RRF_RT_REG_SZ, nullptr, text, &size) == ERROR_SUCCESS ? text : L"";
}

void Write(const std::wstring& key, const wchar_t* name, const std::wstring& value) {
    RegSetKeyValueW(HKEY_CURRENT_USER, key.c_str(), name, REG_SZ, value.c_str(), static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
}

bool IsOurs(const std::wstring& handler) { return _wcsicmp(handler.c_str(), kClass) == 0; }

// A key that says nothing may go, whoever made it.
void RemoveEmpty(const std::wstring& path) {
    RegKey key;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, path.c_str(), 0, KEY_QUERY_VALUE, key.put()) != ERROR_SUCCESS) return;
    DWORD keys = 1, values = 1;
    RegQueryInfoKeyW(key.get(), nullptr, nullptr, nullptr, &keys, nullptr, nullptr, &values, nullptr, nullptr, nullptr, nullptr);
    key.reset();
    if (!keys && !values) RegDeleteKeyW(HKEY_CURRENT_USER, path.c_str());
}

// The processes that hold the library, as Windows' own installer finds them.
std::vector<RM_PROCESS_INFO> Users(const std::wstring& file) {
    DWORD session = 0;
    wchar_t name[CCH_RM_SESSION_KEY + 1]{};
    if (RmStartSession(&session, 0, name) != ERROR_SUCCESS) return {};
    const ScopeExit end([session] { RmEndSession(session); });
    const wchar_t* files[]{file.c_str()};
    UINT needed = 0, count = 0;
    DWORD reasons = 0;
    if (RmRegisterResources(session, 1, files, 0, nullptr, 0, nullptr) != ERROR_SUCCESS ||
        RmGetList(session, &needed, &count, nullptr, &reasons) != ERROR_MORE_DATA)
        return {};
    std::vector<RM_PROCESS_INFO> users(needed);
    count = needed;
    users.resize(RmGetList(session, &needed, &count, users.data(), &reasons) == ERROR_SUCCESS ? count : 0);
    return users;
}

}  // namespace

bool ShowsPictures() {
    std::error_code error;
    return _wcsicmp(Default(HKEY_CURRENT_USER, ServerKey()).c_str(), Library().c_str()) == 0 || !std::filesystem::exists(Library(), error);
}

void ShowPictures(bool show) {
    std::error_code error;
    if (show && !std::filesystem::exists(Library(), error)) return;
    if (show) {
        Write(std::wstring(kClasses) + L"CLSID\\" + kClass, nullptr, kName);
        Write(ServerKey(), nullptr, Library());
        Write(ServerKey(), L"ThreadingModel", L"Apartment");
    } else RegDeleteTreeW(HKEY_CURRENT_USER, (std::wstring(kClasses) + L"CLSID\\" + kClass).c_str());
    for (const wchar_t* kind : kKinds) {
        const std::wstring type = std::wstring(kClasses) + kind, handler = Default(HKEY_CLASSES_ROOT, kind + std::wstring(kThumbnails));
        if (show) {
            if (handler.empty()) Write(type + kThumbnails, nullptr, kClass);
        } else if (IsOurs(handler)) {
            RegDeleteKeyW(HKEY_CURRENT_USER, (type + kThumbnails).c_str());
            RemoveEmpty(type + L"\\ShellEx");
            RemoveEmpty(type);
        }
    }
}

void LetGoOfPictures() {
    for (const RM_PROCESS_INFO& user : Users(Library())) {
        const KernelHandle process(OpenProcess(PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, user.Process.dwProcessId));
        FILETIME began{}, ended{}, kernel{}, own{};
        wchar_t image[1024];
        DWORD length = static_cast<DWORD>(std::size(image));
        // The very process that was found, not a new one with its number; and only one that Windows made for such libraries.
        if (!process || !GetProcessTimes(process.get(), &began, &ended, &kernel, &own) || CompareFileTime(&began, &user.Process.ProcessStartTime) != 0 ||
            !QueryFullProcessImageNameW(process.get(), 0, image, &length) || _wcsicmp(std::filesystem::path(image).filename().c_str(), L"dllhost.exe") != 0)
            continue;
        if (TerminateProcess(process.get(), 0)) WaitForSingleObject(process.get(), 5000);
    }
}

}  // namespace WM::Apps
