// WSmacOS © 2026 Marek Wesołowski - wesmar
// What Windows' privacy settings say about a capability: "webcam", "location".
#pragma once
#include "support/Handle.h"
#include <Windows.h>
#include <string>
#include <utility>

namespace WM {

inline std::wstring ConsentKey(const wchar_t* capability) {
    return std::wstring(L"Software\\Microsoft\\Windows\\CurrentVersion\\CapabilityAccessManager\\ConsentStore\\") + capability;
}

// For the computer, for the user, and for desktop apps, as one text to compare.
inline std::wstring Consent(const wchar_t* capability) {
    std::wstring all;
    for (const auto& [root, below] : {std::pair{HKEY_LOCAL_MACHINE, L""}, std::pair{HKEY_CURRENT_USER, L""}, std::pair{HKEY_CURRENT_USER, L"\\NonPackaged"}}) {
        wchar_t value[32]{};
        DWORD size = sizeof value;
        if (RegGetValueW(root, (ConsentKey(capability) + below).c_str(), L"Value", RRF_RT_REG_SZ, nullptr, value, &size) == ERROR_SUCCESS) all += value;
        all += L';';
    }
    return all;
}

// Tells when something changes there, which every use of the capability by any program does as well.
struct ConsentWatch {
    ConsentWatch(HKEY root, const wchar_t* capability) {
        if (RegOpenKeyExW(root, ConsentKey(capability).c_str(), 0, KEY_NOTIFY, key.put()) == ERROR_SUCCESS) Again();
    }
    void Again() const { RegNotifyChangeKeyValue(key.get(), TRUE, REG_NOTIFY_CHANGE_LAST_SET, changed.get(), TRUE); }
    const KernelHandle changed{CreateEventW(nullptr, FALSE, FALSE, nullptr)};
    RegKey key;
};

}  // namespace WM
