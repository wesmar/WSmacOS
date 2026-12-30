// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "support/Settings.h"
#include "support/Config.h"
#include <algorithm>
#include <iterator>
#include <utility>

namespace WM::Settings {

const std::wstring& Trial() {
    static const std::wstring end = [] {
        wchar_t name[33]{};  // no name, a longer one or one with other characters: the settings of the person
        const DWORD length = GetEnvironmentVariableW(L"WSMACOS_SETTINGS", name, static_cast<DWORD>(std::size(name)));
        const bool good = length && length < std::size(name) &&
                          std::all_of(
                              name, name + length, [](wchar_t c) { return (c >= L'0' && c <= L'9') || (c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z'); });
        return good ? L"-" + std::wstring(name) : std::wstring();
    }();
    return end;
}

const wchar_t* Key() {
    static const std::wstring key = Config::kRegKey + Trial();
    return key.c_str();
}

std::wstring Read(const wchar_t* name, std::wstring_view fallback) {
    DWORD bytes = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, Key(), name, RRF_RT_REG_SZ, nullptr, nullptr, &bytes) != ERROR_SUCCESS ||
        bytes < sizeof(wchar_t))
        return std::wstring(fallback);
    std::vector<wchar_t> buffer(bytes / sizeof(wchar_t) + 1, L'\0');
    bytes = static_cast<DWORD>(buffer.size() * sizeof(wchar_t));
    if (RegGetValueW(HKEY_CURRENT_USER, Key(), name, RRF_RT_REG_SZ, nullptr, buffer.data(), &bytes) != ERROR_SUCCESS)
        return std::wstring(fallback);
    return buffer.data();
}

void Write(const wchar_t* name, const std::wstring& value) {
    RegSetKeyValueW(HKEY_CURRENT_USER, Key(), name, REG_SZ, value.c_str(),
                    static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
}

DWORD ReadDword(const wchar_t* name, DWORD fallback) {
    DWORD value = 0, bytes = sizeof value;
    if (RegGetValueW(HKEY_CURRENT_USER, Key(), name, RRF_RT_REG_DWORD, nullptr, &value, &bytes) != ERROR_SUCCESS)
        return fallback;
    return value;
}

void WriteDword(const wchar_t* name, DWORD value) {
    RegSetKeyValueW(HKEY_CURRENT_USER, Key(), name, REG_DWORD, &value, sizeof value);
}

std::vector<std::wstring> ReadList(const wchar_t* name) {
    DWORD bytes = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, Key(), name, RRF_RT_REG_MULTI_SZ, nullptr, nullptr, &bytes) != ERROR_SUCCESS ||
        bytes < sizeof(wchar_t))
        return {};
    std::vector<wchar_t> buffer(bytes / sizeof(wchar_t) + 2, L'\0');
    bytes = static_cast<DWORD>(buffer.size() * sizeof(wchar_t));
    if (RegGetValueW(HKEY_CURRENT_USER, Key(), name, RRF_RT_REG_MULTI_SZ, nullptr, buffer.data(), &bytes) != ERROR_SUCCESS)
        return {};
    std::vector<std::wstring> items;
    for (const wchar_t* item = buffer.data(); *item; item += wcslen(item) + 1) items.emplace_back(item);
    return items;
}

void WriteList(const wchar_t* name, const std::vector<std::wstring>& items) {
    std::wstring value;
    for (const std::wstring& item : items)
        if (!item.empty()) value.append(item).push_back(L'\0');
    if (value.empty()) value.push_back(L'\0');  // an empty list is two NULs
    value.push_back(L'\0');
    RegSetKeyValueW(HKEY_CURRENT_USER, Key(), name, REG_MULTI_SZ, value.data(), static_cast<DWORD>(value.size() * sizeof(wchar_t)));
}

bool Exists(const wchar_t* name) {
    return RegGetValueW(HKEY_CURRENT_USER, Key(), name, RRF_RT_ANY, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
}

void RemoveAll() { RegDeleteTreeW(HKEY_CURRENT_USER, Key()); }

Watch::Watch(std::function<void()> changed) : m_changed(std::move(changed)), m_end(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {
    if (m_end) m_thread = std::jthread([this] { Work(); });
}

Watch::~Watch() {
    if (m_end) SetEvent(m_end.get());
}

void Watch::Work() const {
    SetThreadDescription(GetCurrentThread(), L"WSmacOS settings");
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, Key(), 0, nullptr, 0, KEY_NOTIFY, nullptr, &key, nullptr) != ERROR_SUCCESS) return;
    const ScopeExit close([key] { RegCloseKey(key); });
    const KernelHandle changed(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    const HANDLE events[]{m_end.get(), changed.get()};
    // Asked for before the call: what changes during it is told as well.
    while (changed && RegNotifyChangeKeyValue(key, FALSE, REG_NOTIFY_CHANGE_LAST_SET, changed.get(), TRUE) == ERROR_SUCCESS &&
           WaitForMultipleObjects(static_cast<DWORD>(std::size(events)), events, FALSE, INFINITE) == WAIT_OBJECT_0 + 1)
        m_changed();
}

}  // namespace WM::Settings
