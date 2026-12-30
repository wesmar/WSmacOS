// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "apps/FileTypes.h"
#include "apps/Thumbnails.h"
#include "support/Settings.h"
#include "support/Text.h"
#include <Windows.h>
#include <ShlObj.h>
#include <string>

namespace WM::Apps {
namespace {

constexpr wchar_t kSetting[] = L"OpenFiles", kType[] = L"WSmacOS.File", kClasses[] = L"Software\\Classes\\";
constexpr const wchar_t* kKinds[]{L".dmg", L".pkg"};

std::wstring Key(std::wstring_view rest) { return kClasses + std::wstring(rest); }

LSTATUS Write(const std::wstring& key, const wchar_t* name, const std::wstring& value) {
    return RegSetKeyValueW(HKEY_CURRENT_USER, key.c_str(), name, REG_SZ, value.c_str(), static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
}

// The default value of a key of HKEY_CLASSES_ROOT: that of the user before that of the computer.
std::wstring Default(const std::wstring& key) {
    wchar_t text[512]{};
    DWORD size = sizeof text;
    return RegGetValueW(HKEY_CLASSES_ROOT, key.c_str(), nullptr, RRF_RT_REG_SZ, nullptr, text, &size) == ERROR_SUCCESS ? text : L"";
}

std::wstring Command() { return L"\"" + ModulePath() + L"\" install-app --window \"%1\""; }

}  // namespace

bool TakesFiles() { return Default(std::wstring(kType) + L"\\shell\\open\\command") == Command(); }

namespace {

// An empty key says nothing, so it may go, whoever made it.
void RemoveEmpty(const std::wstring& path) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, path.c_str(), 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) return;
    DWORD keys = 0, values = 0;
    const LSTATUS status = RegQueryInfoKeyW(key, nullptr, nullptr, nullptr, &keys, nullptr, nullptr, &values, nullptr, nullptr, nullptr, nullptr);
    RegCloseKey(key);
    if (status == ERROR_SUCCESS && !keys && !values) RegDeleteKeyW(HKEY_CURRENT_USER, path.c_str());
}

Result<> Register(bool take) {
    LSTATUS status = ERROR_SUCCESS;
    const auto write = [&](const std::wstring& key, const wchar_t* name, const std::wstring& value) {
        if (status == ERROR_SUCCESS) status = Write(key, name, value);
    };
    if (take) {
        write(Key(kType), nullptr, Text::Get(IDS_FILE_TYPE));
        write(Key(kType) + L"\\DefaultIcon", nullptr, L"\"" + ModulePath() + L"\",0");
        write(Key(kType) + L"\\shell\\open\\command", nullptr, Command());
        // The picture of the file is its icon already: no small one in its corner, no frame, and from 16 pixels on.
        write(Key(kType), L"TypeOverlay", {});
        for (const auto& [name, value] : {std::pair(L"Treatment", DWORD{0}), std::pair(L"ThumbnailCutoff", DWORD{1})})
            if (status == ERROR_SUCCESS) status = RegSetKeyValueW(HKEY_CURRENT_USER, Key(kType).c_str(), name, REG_DWORD, &value, sizeof value);
    } else RegDeleteTreeW(HKEY_CURRENT_USER, Key(kType).c_str());
    for (const wchar_t* kind : kKinds) {
        const std::wstring owner = Default(kind), others = Key(kind) + L"\\OpenWithProgids";
        if (take) {
            write(others, kType, {});
            if (owner.empty()) write(Key(kind), nullptr, kType);
        } else {
            RegDeleteKeyValueW(HKEY_CURRENT_USER, others.c_str(), kType);
            if (owner == kType) RegDeleteKeyValueW(HKEY_CURRENT_USER, Key(kind).c_str(), nullptr);
            RemoveEmpty(others);
            RemoveEmpty(Key(kind));
        }
    }
    ShowPictures(take);
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return status == ERROR_SUCCESS ? Result<>{} : Fail(ErrorText(Text::Get(IDS_MI_TAKE_FILES), static_cast<unsigned long>(status)));
}

}  // namespace

Result<> TakeFiles(bool take) {
    Settings::WriteDword(kSetting, take ? 1 : 0);
    return Register(take);
}

void ForgetFiles() { (void)Register(false); }

void TakeFilesAtFirst() {
    if (Settings::ReadDword(kSetting, 1) && (!TakesFiles() || !ShowsPictures())) (void)TakeFiles(true);
}

}  // namespace WM::Apps
