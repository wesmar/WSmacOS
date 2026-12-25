// WSmacOS © 2026 Marek Wesołowski - wesmar
// A USB device that we make up: it answers the standard requests (USB 3.0, 9.4) from its descriptors.
// What makes it a camera or a card reader is asked of the class that derives from it.
#pragma once
#include "usb/Peripheral.h"
#include <array>
#include <string>

namespace WM::Usb {

class Gadget : public Peripheral {
public:
    [[nodiscard]] Speed speed() const noexcept final { return Speed::Super; }
    void Start(std::shared_ptr<const Transfer> transfer) final;
    void Reset() override;

protected:
    struct Descriptors {
        UINT16 vendor, product;
        std::array<BYTE, 3> kind;         // class, subclass and protocol; 0: each interface has its own
        std::vector<BYTE> configuration;  // all of it but the header: interfaces and endpoints
        BYTE interfaces;
        std::wstring name;
    };
    void Describe(Descriptors descriptors);

    // A request of the class of the device or of its maker, or for a descriptor of an interface. `data` is what the guest sent, or has the
    // size of what it wants at most and gets the answer. False: there is no such request.
    virtual bool Answer(const Setup& setup, std::vector<BYTE>& data) = 0;
    // A transfer of any other endpoint.
    virtual void Move(std::shared_ptr<const Transfer> transfer) = 0;

private:
    bool Standard(const Setup& setup, std::vector<BYTE>& data);
    bool Descriptor(const Setup& setup, std::vector<BYTE>& data) const;
    [[nodiscard]] bool Has(BYTE interfaceNumber, UINT16 setting) const;

    Descriptors m_descriptors{};
    BYTE m_configuration = 0;
    std::vector<BYTE> m_settings;  // that each interface is in
};

// Little endian, as all of USB.
inline void Append(std::vector<BYTE>& to, std::initializer_list<int> bytes) {
    for (const int byte : bytes) to.push_back(static_cast<BYTE>(byte));
}
template <class Number>
void AppendNumber(std::vector<BYTE>& to, Number number) {
    for (std::size_t i = 0; i < sizeof number; ++i) to.push_back(static_cast<BYTE>(number >> 8 * i));
}

// An endpoint, of type 1 (isochronous), 2 (bulk) or 3 (interrupt), with the words of USB 3 that come after it.
void AppendPipe(std::vector<BYTE>& to, BYTE address, BYTE type, UINT16 packet, BYTE interval = 0);

}  // namespace WM::Usb
