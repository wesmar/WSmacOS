// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "windows/Keys.h"
#include <iterator>
#include <utility>

namespace WM::Windows {
namespace {

constexpr std::uint16_t kTab = 0x2B, kControl = 0xE0, kShift = 0xE1, kOption = 0xE2, kCommand = 0xE3, kRightControl = 0xE4, kRightShift = 0xE5,
                        kRightOption = 0xE6;

// Scan codes of set 1, as Windows gives them, to usages. 0: no such key, or none that macOS knows.
constexpr std::uint8_t kPlain[]{0x00, 0x29, 0x1E, 0x1F, 0x20, 0x21, 0x22, 0x23, 0x24,
                                0x25, 0x26, 0x27, 0x2D, 0x2E, 0x2A, 0x2B,  // escape, 1 to 0, - = backspace, tab
                                0x14, 0x1A, 0x08, 0x15, 0x17, 0x1C, 0x18, 0x0C, 0x12,
                                0x13, 0x2F, 0x30, 0x28, 0xE0, 0x04, 0x16,  // q to p, [ ] return, control, a s
                                0x07, 0x09, 0x0A, 0x0B, 0x0D, 0x0E, 0x0F, 0x33, 0x34,
                                0x35, 0xE1, 0x31, 0x1D, 0x1B, 0x06, 0x19,  // d to l, ; ' `, shift, \ z x c v
                                0x05, 0x11, 0x10, 0x36, 0x37, 0x38, 0xE5, 0x55, 0xE2,
                                0x2C, 0x39, 0x3A, 0x3B, 0x3C, 0x3D, 0x3E,  // b n m , . /, shift, keypad *, alt, space, caps lock, F1 to F5
                                0x3F, 0x40, 0x41, 0x42, 0x43, 0x53, 0x47, 0x5F, 0x60,
                                0x61, 0x56, 0x5C, 0x5D, 0x5E, 0x57, 0x59,               // F6 to F10, num lock, scroll lock, keypad 7 to 1
                                0x5A, 0x5B, 0x62, 0x63, 0x00, 0x00, 0x64, 0x44, 0x45};  // keypad 2 3 0 ., ISO key, F11, F12
struct Extended {
    std::uint8_t scan, usage;
};
constexpr Extended kExtended[]{{0x1C, 0x58}, {0x1D, 0xE4}, {0x35, 0x54}, {0x37, 0x46}, {0x38, 0xE6}, {0x47, 0x4A}, {0x48, 0x52}, {0x49, 0x4B}, {0x4B, 0x50},
                               {0x4D, 0x4F}, {0x4F, 0x4D}, {0x50, 0x51}, {0x51, 0x4E}, {0x52, 0x49}, {0x53, 0x4C}};

std::uint16_t UsageOf(UINT scan, bool extended) {
    if (!extended) return scan < std::size(kPlain) ? kPlain[scan] : std::uint16_t{0};
    for (const auto& [code, usage] : kExtended)
        if (code == scan) return usage;
    return 0;
}

// The right Alt key of many layouts comes as a left Ctrl and an Alt, both at the same moment.
bool OfAltGr(LONG time) {
    MSG next;
    return PeekMessageW(&next, nullptr, WM_KEYFIRST, WM_KEYLAST, PM_NOREMOVE) && next.time == static_cast<DWORD>(time) && next.wParam == VK_MENU &&
           HIWORD(next.lParam) & KF_EXTENDED;
}

}  // namespace

void Keys::Press(std::uint16_t usage) {
    if (m_held.insert(usage).second) m_send(usage, true);
}

void Keys::Let(std::uint16_t usage) {
    if (m_held.erase(usage)) m_send(usage, false);
}

bool Keys::Commands() const { return m_held.size() == 1 && m_held.contains(kCommand); }

bool Keys::Options() const { return m_held.size() == 1 && m_held.contains(kOption); }

void Keys::Release() {
    m_tap = false;
    for (const std::uint16_t usage : std::exchange(m_held, {})) m_send(usage, false);
}

bool Keys::Take(UINT message, WPARAM key, LPARAM facts, bool control) {
    const bool down = message == WM_KEYDOWN || message == WM_SYSKEYDOWN;
    const WORD flags = HIWORD(facts);
    if (down && flags & KF_REPEAT) return false;  // macOS repeats a key by itself
    UINT scan = LOBYTE(flags);
    if (!scan) scan = MapVirtualKeyW(static_cast<UINT>(key), MAPVK_VK_TO_VSC);  // from a program that types
    const std::uint16_t usage = UsageOf(scan, (flags & KF_EXTENDED) != 0);
    const bool tapped = !down && usage == kOption && std::exchange(m_tap, false);
    m_tap = down && usage == kOption && m_held.empty();
    if (!usage) return false;
    if (usage == kControl) {
        if (OfAltGr(GetMessageTime())) return false;
        if (down) {
            Press(control ? kControl : kCommand);
            return false;
        }
        Let(kCommand);
        Let(kControl);
        return false;
    }
    if (usage == kTab && down && m_held.contains(kCommand)) {
        Let(kCommand);
        Press(kControl);
    }
    down ? Press(usage) : Let(usage);
    // Windows does not tell when the second of two Shift keys is let go.
    if (!down && (usage == kShift || usage == kRightShift)) Let(usage == kShift ? kRightShift : kShift);
    return tapped;
}

}  // namespace WM::Windows
