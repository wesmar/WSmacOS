// WSmacOS © 2026 Marek Wesołowski - wesmar
// Per-user settings in HKCU\Software\KVC\WSmacOS (shared by the GUI and the command line).
#pragma once
#include "support/Handle.h"
#include <Windows.h>
#include <functional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace WM::Settings {

std::wstring Read(const wchar_t* name, std::wstring_view fallback = {});
void Write(const wchar_t* name, const std::wstring& value);
DWORD ReadDword(const wchar_t* name, DWORD fallback);
void WriteDword(const wchar_t* name, DWORD value);
// A list (REG_MULTI_SZ); empty items are not kept.
std::vector<std::wstring> ReadList(const wchar_t* name);
void WriteList(const wchar_t* name, const std::vector<std::wstring>& items);
bool Exists(const wchar_t* name);
void RemoveAll();

// Calls `changed`, on a thread of its own, after any program has changed any of the settings.
class Watch {
public:
    explicit Watch(std::function<void()> changed);
    ~Watch();  // waits for the end of a call
    Watch(const Watch&) = delete;
    Watch& operator=(const Watch&) = delete;

private:
    void Work() const;

    std::function<void()> m_changed;
    KernelHandle m_end;
    std::jthread m_thread;
};

}  // namespace WM::Settings
