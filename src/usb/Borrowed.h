// WSmacOS © 2026 Marek Wesołowski - wesmar
// A real USB device that Windows has given away: macOS speaks to it through WinUSB and brings its own driver.
#pragma once
#include "usb/Operations.h"
#include <array>
#include <optional>
#include <string>
#include <winusb.h>

namespace WM::Usb {

class Borrowed final : public Peripheral {
public:
    // Nothing when it cannot be opened.
    static std::shared_ptr<Borrowed> Open(const std::wstring& path);
    ~Borrowed() override;

    [[nodiscard]] Speed speed() const noexcept override { return m_speed; }
    void Start(std::shared_ptr<const Transfer> transfer) override;
    void Abort(BYTE endpoint) override { m_operations.Abort(endpoint); }
    void Reset() override;

private:
    struct Part {  // one of its interfaces
        WINUSB_INTERFACE_HANDLE handle;
        BYTE number, setting;
    };

    explicit Borrowed(FileHandle file) : m_operations(std::move(file)) {}
    bool Learn();
    void FindPipes();
    bool Choose(BYTE number, BYTE setting);
    void Control(std::shared_ptr<const Transfer> transfer);
    std::optional<bool> Settle(const Setup& setup);  // what must not reach the device; nothing: pass it on
    [[nodiscard]] WINUSB_INTERFACE_HANDLE For(const Setup& setup) const;

    Speed m_speed = Speed::High;
    std::vector<Part> m_parts;
    std::array<WINUSB_INTERFACE_HANDLE, 256> m_pipes{};  // by the address of the endpoint
    Operations m_operations;
};

}  // namespace WM::Usb
