// WSmacOS © 2026 Marek Wesołowski - wesmar
// A folder that another computer shares, as a drive of Windows. Two logon sessions keep drive letters of their own: the
// desktop's (Explorer and what it starts) and that of programs run as administrator, as this one. The drive gets one letter
// that is free in both, and is there in both.
#pragma once
#include "support/Common.h"
#include <Windows.h>
#include <string>
#include <utility>

namespace WM::Bridges {

class DriveLetter {
public:
    // `remote`: \\server\share. Waits for the server.
    static Result<DriveLetter> Map(const std::wstring& remote, const std::wstring& user, std::wstring password, const std::wstring& label);
    // What a program that was ended by force left behind; its server is gone.
    static void Forget() { Remove(kGoneMs); }

    DriveLetter(DriveLetter&& other) noexcept : m_letter(std::exchange(other.m_letter, {})), m_patience(other.m_patience) {}
    DriveLetter& operator=(DriveLetter&&) = delete;
    ~DriveLetter();

    [[nodiscard]] const std::wstring& letter() const noexcept { return m_letter; }  // "Z:"
    // How long the removal waits for what is still to be written, before it ends the connection. Without a word: for ever.
    static constexpr DWORD kGoneMs = 200, kLeavingMs = 1000;  // the server is gone; it goes soon
    void Hurry(DWORD patience) noexcept { m_patience = patience; }

private:
    explicit DriveLetter(std::wstring letter) : m_letter(std::move(letter)) {}

    static void Remove(DWORD patience);

    std::wstring m_letter;
    DWORD m_patience = INFINITE;
};

}  // namespace WM::Bridges
