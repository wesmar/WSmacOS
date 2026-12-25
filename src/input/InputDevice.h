// WSmacOS © 2026 Marek Wesołowski - wesmar
// The keyboard and the pointer: PCI device 1234:5249, read by HyperVHostKeyboard in our
// MacHyperVSupport. Register 0 is a magic; register 4 takes the next key off its queue and
// register 8 the next place of the pointer, 0 when there is none.
#pragma once
#include "pci/Device.h"
#include <deque>

namespace WM::Input {

class InputDevice final : public Pci::Device {
public:
    InputDevice();
    // A key of the USB HID keyboard page went down or up. Keys the Mac does not know are not sent.
    void Key(std::uint16_t usage, bool down);
    // The pointer is at a pixel of a picture of this size, with these buttons held: bit 0 left,
    // 1 right, 2 middle, 3 and 4 the side buttons.
    void Pointer(std::uint32_t x, std::uint32_t y, std::uint32_t width, std::uint32_t height, std::uint32_t buttons);

    [[nodiscard]] std::uint64_t sent() const noexcept { return m_sent; }
    [[nodiscard]] std::uint64_t taken() const noexcept { return m_taken; }

private:
    UINT32 ReadRegister(UINT64 offset, bool whole) override;
    void WriteRegister(UINT64, UINT32) override {}
    void Reset() override;

    std::mutex m_queueLock;
    std::deque<UINT32> m_keys, m_places;
    UINT32 m_buttons = 0;  // of the last place the guest took
    std::atomic<std::uint64_t> m_sent = 0, m_taken = 0;
};

}  // namespace WM::Input
