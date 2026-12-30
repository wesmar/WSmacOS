// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "usb/Gadget.h"
#include <algorithm>

namespace WM::Usb {
namespace {

enum Request : BYTE {
    kGetStatus = 0,
    kClearFeature = 1,
    kSetFeature = 3,
    kGetDescriptor = 6,
    kGetConfiguration = 8,
    kSetConfiguration,
    kGetInterface,
    kSetInterface,
    kSetSel = 0x30,
    kSetIsochronousDelay
};
enum Kind : BYTE { kDevice = 1, kConfiguration, kString, kInterface, kObjects = 15 };

constexpr UINT32 kMostControl = 0x1'0000;
constexpr int kNameString = 1;

}  // namespace

void Gadget::Describe(Descriptors descriptors) {
    m_descriptors = std::move(descriptors);
    m_settings.assign(m_descriptors.interfaces, 0);
}

void Gadget::Reset() {
    m_configuration = 0;
    std::ranges::fill(m_settings, BYTE{0});
}

void Gadget::Start(std::shared_ptr<const Transfer> transfer) {
    if (transfer->endpoint != 0) return Move(std::move(transfer));
    const Setup& setup = transfer->setup;
    const UINT32 length = std::min<UINT32>(setup.length, std::min(transfer->length, kMostControl));
    std::vector<BYTE> data(length);
    if (!setup.in() && length && !transfer->Read(0, data.data(), length)) return transfer->Finish(End::Broken, 0);
    const bool good = (setup.type & 0x60) == 0 ? Standard(setup, data) : Answer(setup, data);
    if (!good) return transfer->Finish(End::Stalled, 0);
    if (!setup.in()) return transfer->Finish(End::Good, length);
    const UINT32 size = std::min(static_cast<UINT32>(data.size()), length);
    if (size && !transfer->Write(0, data.data(), size)) return transfer->Finish(End::Broken, 0);
    transfer->Finish(End::Good, size);
}

bool Gadget::Standard(const Setup& setup, std::vector<BYTE>& data) {
    switch (setup.request) {
    case kGetDescriptor: return (setup.type & 0x1F) == 0 ? Descriptor(setup, data) : Answer(setup, data);
    case kGetStatus: data = {static_cast<BYTE>((setup.type & 0x1F) == 0 ? 1 : 0), 0}; return true;  // it needs no power of the port
    case kGetConfiguration: data = {m_configuration}; return true;
    case kGetInterface:
        if (setup.index >= m_settings.size()) return false;
        data = {m_settings[setup.index]};
        return true;
    case kSetConfiguration:
        std::ranges::fill(m_settings, BYTE{0});
        m_configuration = static_cast<BYTE>(setup.value);
        return setup.value <= 1;
    case kSetInterface:
        if (setup.index >= m_settings.size() || !Has(static_cast<BYTE>(setup.index), setup.value)) return false;
        m_settings[setup.index] = static_cast<BYTE>(setup.value);
        return true;
    case kClearFeature: case kSetFeature: case kSetSel: case kSetIsochronousDelay: return true;  // a halt belongs to the controller, the rest to saving power
    default: return false;
    }
}

bool Gadget::Has(BYTE interfaceNumber, UINT16 setting) const {
    const auto& all = m_descriptors.configuration;
    for (std::size_t at = 0; at + 3 < all.size() && all[at]; at += all[at])
        if (all[at + 1] == kInterface && all[at + 2] == interfaceNumber && all[at + 3] == setting) return true;
    return false;
}

void AppendPipe(std::vector<BYTE>& to, BYTE address, BYTE type, UINT16 packet, BYTE interval) {
    Append(to, {7, 5, address, type});
    AppendNumber(to, packet);
    Append(to, {interval, 6, 0x30, 0, 0});
    AppendNumber(to, type == 2 ? UINT16{0} : packet);
}

bool Gadget::Descriptor(const Setup& setup, std::vector<BYTE>& data) const {
    const auto& [vendor, product, kind, configuration, interfaces, name] = m_descriptors;
    data.clear();
    switch (setup.value >> 8) {
    case kDevice:
        Append(data, {18, kDevice, 0x00, 0x03, kind[0], kind[1], kind[2], 9});  // USB 3.0, control packets of 2^9 bytes
        AppendNumber(data, vendor);
        AppendNumber(data, product);
        Append(data, {0x00, 0x01, 0, kNameString, 0, 1});
        return true;
    case kConfiguration:
        Append(data, {9, kConfiguration});
        AppendNumber(data, static_cast<UINT16>(9 + configuration.size()));
        Append(data, {interfaces, 1, 0, 0xC0, 0});
        data.append_range(configuration);
        return true;
    case kString:
        if ((setup.value & 0xFF) > kNameString) return false;
        Append(data, {0, kString});
        if ((setup.value & 0xFF) == 0) AppendNumber(data, UINT16{0x0409});  // English, the only language
        else for (const wchar_t c : name.substr(0, 126)) AppendNumber(data, static_cast<UINT16>(c));
        data[0] = static_cast<BYTE>(data.size());
        return true;
    case kObjects:  // what USB 3 wants to know: no sleeping of the link, any speed, and how long it takes to wake up
        Append(data, {5, kObjects, 22, 0, 2, 7, 16, 2, 0, 0, 0, 0, 10, 16, 3, 0, 0x0E, 0, 1, 0, 0, 0});
        return true;
    default: return false;
    }
}

}  // namespace WM::Usb
