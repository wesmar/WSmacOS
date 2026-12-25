// WSmacOS © 2026 Marek Wesołowski - wesmar
// Pairing with an LE device. Windows pairs with it for real and keeps the keys of the radio link;
// towards macOS this side answers as a device with LE legacy pairing, so that macOS has a bond too.
//
// A device that shows a number wants it typed: macOS asks for it, and Windows needs it. But macOS
// never says the number, it only proves that it knows it, and wants the same proof from us, whose
// first half is due before its own. So the first half is made up; the number is found by trying all
// million of them against the proof of macOS, and then our second half is calculated to fit.
//
// Used by one thread, but for what Windows does: that is kept, and `wake` called in its thread.
#pragma once
#include "bluetooth/Crypto.h"
#include "bluetooth/LeLink.h"
#include <winrt/Windows.Devices.Bluetooth.h>
#include <functional>
#include <memory>
#include <vector>

namespace WM::Bt {

class LePairing {
public:
    using SendFn = std::function<void(std::vector<std::uint8_t>)>;  // a message of the Security Manager to macOS
    LePairing(const LinkAddresses& peers, winrt::Windows::Devices::Bluetooth::BluetoothLEDevice device, SendFn send, std::function<void()> wake);
    ~LePairing();

    void OnMessage(const std::vector<std::uint8_t>& message);
    void OnWindows();    // after `wake`
    void OnEncrypted();  // macOS has encrypted the link

private:
    struct Windows;
    enum class Step { None, Windows, Confirm, Random, Typed, Keys };

    void Begin(const std::vector<std::uint8_t>& request);
    void Respond(bool number);
    void Confirm(const std::vector<std::uint8_t>& message);
    void Random(const std::vector<std::uint8_t>& message);
    void Fail(std::uint8_t reason);

    LinkAddresses m_peers;
    winrt::Windows::Devices::Bluetooth::BluetoothLEDevice m_device;
    SendFn m_send;
    std::function<void()> m_wake;
    std::shared_ptr<Windows> m_windows;  // of the pairing that runs
    Step m_step = Step::None;
    bool m_number = false;  // macOS has to type one
    std::array<std::uint8_t, 7> m_request{}, m_response{};
    Block m_theirs{}, m_ours{};  // the confirm values
    Block m_random{};            // that belongs to ours
};

}  // namespace WM::Bt
