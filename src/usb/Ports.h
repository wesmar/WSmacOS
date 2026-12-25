// WSmacOS © 2026 Marek Wesołowski - wesmar
// Devices of Windows that stay with Windows, and are shown to macOS as one of the kinds it has a driver
// for: a serial port, and a security key (FIDO).
#pragma once
#include "usb/Gadget.h"
#include "usb/Operations.h"

namespace WM::Usb {

struct Maker {  // what a device says it is
    UINT16 vendor, product;
    std::wstring name;
};

// As a modem (CDC ACM): /dev/cu.usbmodem...
class SerialPort final : public Gadget {
public:
    static std::shared_ptr<SerialPort> Open(const std::wstring& path, const Maker& maker);
    ~SerialPort() override;

    void Abort(BYTE endpoint) override;
    void Reset() override;

private:
    SerialPort(FileHandle file, const Maker& maker);
    bool Answer(const Setup& setup, std::vector<BYTE>& data) override;
    void Move(std::shared_ptr<const Transfer> transfer) override;

    DCB m_was{.DCBlength = sizeof(DCB)};
    COMMTIMEOUTS m_waits{};
    std::mutex m_lock;
    std::shared_ptr<const Transfer> m_listening;  // for news of the lines, which it is told once
    bool m_told = false;
    Operations m_operations;
};

class SecurityKey final : public Gadget {
public:
    static std::shared_ptr<SecurityKey> Open(const std::wstring& path, const Maker& maker);

    void Abort(BYTE endpoint) override { m_operations.Abort(endpoint); }

private:
    SecurityKey(FileHandle file, const Maker& maker);
    bool Answer(const Setup& setup, std::vector<BYTE>& data) override;
    void Move(std::shared_ptr<const Transfer> transfer) override;

    Operations m_operations;
};

}  // namespace WM::Usb
