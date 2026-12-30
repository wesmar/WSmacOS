// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "input/InputDevice.h"
#include <algorithm>
#include <iterator>

namespace WM::Input {
namespace {

constexpr UINT32 kMagic = 0x494D5357, kNextKey = 4, kNextPlace = 8;
constexpr std::size_t kLimit = 256;  // nobody reads before the driver is there

// A place in one register: 13 bits across, 13 bits down, 5 buttons and a bit that is always set. That
// is finer than the pixels of any screen up to 8192 wide, and one read for the guest.
constexpr UINT32 kPlaceMax = 0x1FFF, kButtonShift = 26, kButtons = 0x1Fu << kButtonShift, kValid = 0x8000'0000;

constexpr Pci::Identity kIdentity{
    .emulator = {0x7d6f3c52, 0x5247, 0x4b1e, {0x9a, 0x31, 0x57, 0x53, 0x6d, 0x61, 0x63, 0x03}},
    .instance = {0x7d6f3c52, 0x5249, 0x4b1f, {0x9a, 0x31, 0x57, 0x53, 0x6d, 0x61, 0x63, 0x04}},
    .ids =
        {.VendorID = 0x1234,
         .DeviceID = 0x5249,
         .RevisionID = 1,
         .ProgIf = 0,
         .SubClass = 0x00,
         .BaseClass = 0x09,
         .SubVendorID = 0x1234,
         .SubSystemID = 0x5249},
    .bars = {0xFFFFF000u}};

// USB HID keyboard page, from usage 0x04, to the Mac's virtual key codes.
constexpr BYTE kKeys[]{0x00, 0x0B, 0x08, 0x02, 0x0E, 0x03, 0x05, 0x04, 0x22, 0x26, 0x28, 0x25, 0x2E, 0x2D, 0x1F, 0x23, 0x0C, 0x0F,
                       0x01, 0x11, 0x20, 0x09, 0x0D, 0x07, 0x10, 0x06,                                                               // a-z
                       0x12, 0x13, 0x14, 0x15, 0x17, 0x16, 0x1A, 0x1C, 0x19, 0x1D,                                                   // 1-0
                       0x24, 0x35, 0x33, 0x30, 0x31, 0x1B, 0x18, 0x21, 0x1E, 0x2A, 0x2A, 0x29, 0x27, 0x32, 0x2B, 0x2F, 0x2C, 0x39,   // return to caps lock
                       0x7A, 0x78, 0x63, 0x76, 0x60, 0x61, 0x62, 0x64, 0x65, 0x6D, 0x67, 0x6F,                                       // F1-F12
                       0x69, 0x6B, 0x71, 0x72, 0x73, 0x74, 0x75, 0x77, 0x79, 0x7C, 0x7B, 0x7D, 0x7E,                                 // print screen to up
                       0x47, 0x4B, 0x43, 0x4E, 0x45, 0x4C, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5B, 0x5C, 0x52, 0x41, 0x0A};  // keypad, ISO key
constexpr BYTE kModifiers[]{0x3B, 0x38, 0x3A, 0x37, 0x3E, 0x3C, 0x3D, 0x36};  // from usage 0xE0

int MacKeyCode(std::uint16_t usage) {
    if (usage >= 0x04 && usage < 0x04 + std::size(kKeys)) return kKeys[usage - 0x04];
    if (usage >= 0xE0 && usage < 0xE0 + std::size(kModifiers)) return kModifiers[usage - 0xE0];
    return -1;
}

}  // namespace

InputDevice::InputDevice() : Device(kIdentity) {}

void InputDevice::Key(std::uint16_t usage, bool down) {
    const int code = MacKeyCode(usage);
    if (code < 0) return;
    {
        const std::scoped_lock guard(m_queueLock);
        if (m_keys.size() >= kLimit) return;
        m_keys.push_back(kValid | (down ? 0x1'0000u : 0u) | static_cast<UINT32>(code));
    }
    ++m_sent;
    Interrupt();
}

void InputDevice::Pointer(std::uint32_t x, std::uint32_t y, std::uint32_t width, std::uint32_t height, std::uint32_t buttons) {
    // The last pixel is the end of the range, or the pointer would never reach the edge of the screen.
    const auto scale = [](std::uint32_t at, std::uint32_t size) {
        return size < 2 ? 0u : (std::min(at, size - 1) * kPlaceMax + (size - 1) / 2) / (size - 1);
    };
    const UINT32 place = kValid | (buttons << kButtonShift & kButtons) | scale(y, height) << 13 | scale(x, width);
    {
        const std::scoped_lock guard(m_queueLock);
        // Of moves the guest has not taken yet only the last one counts; a press or a release stays where it was made.
        const UINT32 before = m_places.size() > 1 ? m_places[m_places.size() - 2] & kButtons : m_buttons;
        if (!m_places.empty() && ((m_places.back() ^ place) & kButtons) == 0 && before == (place & kButtons)) m_places.back() = place;
        else if (m_places.size() < kLimit) m_places.push_back(place);
        else return;
    }
    Interrupt();
}

UINT32 InputDevice::ReadRegister(UINT64 offset, bool whole) {
    if (offset == 0) return kMagic;
    if (!whole) return 0;
    const std::scoped_lock guard(m_queueLock);
    if (offset == kNextKey && !m_keys.empty()) {
        const UINT32 key = m_keys.front();
        m_keys.pop_front();
        ++m_taken;
        return key;
    }
    if (offset == kNextPlace && !m_places.empty()) {
        const UINT32 place = m_places.front();
        m_places.pop_front();
        m_buttons = place & kButtons;
        return place;
    }
    return 0;
}

void InputDevice::Reset() {
    const std::scoped_lock guard(m_queueLock);
    m_keys.clear();
    m_places.clear();
    m_buttons = 0;
}

}  // namespace WM::Input
