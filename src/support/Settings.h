// WSmacOS © 2026 Marek Wesołowski - wesmar
// Per-user settings in HKCU\Software\KVC\WSmacOS (shared by the GUI and the command line). A program that is started with
// WSMACOS_SETTINGS=Test in its environment has a set of its own, in HKCU\Software\KVC\WSmacOS-Test: a Mac for trials beside
// the one that is used, and none of the two is started in place of the other.
#pragma once
#include "support/Handle.h"
#include <Windows.h>
#include <functional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace WM::Settings {

const wchar_t* Key();  // below HKCU
const std::wstring& Trial();  // the end of its name for a set of its own, or nothing: with one, the Start menu and what else belongs to the person are left alone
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
