// WSmacOS © 2026 Marek Wesołowski - wesmar
// The keyboard of Windows for a single window of macOS. Nothing is taken away from Windows here, so its own shortcuts keep
// working, and those of the Windows key never arrive. Ctrl is therefore Command: Ctrl+C copies, as everywhere in Windows.
// Ctrl+Tab stays Control+Tab, which changes tabs in both systems. The right Ctrl key is Control.
#pragma once
#include <Windows.h>
#include <cstdint>
#include <functional>
#include <set>

namespace WM::Windows {

class Keys {
public:
    using SendFn = std::function<void(std::uint16_t usage, bool down)>;  // USB HID keyboard page
    explicit Keys(SendFn send) : m_send(std::move(send)) {}

    // WM_KEYDOWN, WM_KEYUP and their WM_SYS versions. `control`: Ctrl is Control, as a terminal needs it.
    // Whether the left Alt key was tapped with this: pressed and let go, and nothing in between.
    bool Take(UINT message, WPARAM key, LPARAM facts, bool control);
    // Something else has happened since Alt was pressed: it is no tap.
    void Spoil() { m_tap = false; }
    // Ctrl is held as Command, and nothing beside it.
    [[nodiscard]] bool Commands() const;
    // The same with the left Alt key.
    [[nodiscard]] bool Options() const;
    // The keyboard goes to somebody else.
    void Release();

private:
    void Press(std::uint16_t usage);
    void Let(std::uint16_t usage);

    SendFn m_send;
    std::set<std::uint16_t> m_held;  // as macOS knows them
    bool m_tap = false;
};

}  // namespace WM::Windows
