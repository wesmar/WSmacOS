// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "usb/Borrowed.h"
#include <algorithm>
#pragma comment(lib, "winusb.lib")

namespace WM::Usb {
namespace {

enum Request : BYTE { kClearFeature = 1, kSetInterface = 11 };
constexpr BYTE kToInterface = 1, kToEndpoint = 2;  // whom a request is for

}  // namespace

std::shared_ptr<Borrowed> Borrowed::Open(const std::wstring& path) {
    FileHandle file(
        CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr));
    if (!file) return nullptr;
    std::shared_ptr<Borrowed> device(new Borrowed(std::move(file)));
    return device->m_operations && device->Learn() ? device : nullptr;
}

Borrowed::~Borrowed() {
    m_operations.AbortAll();
    Reset();
    for (auto part = m_parts.rbegin(); part != m_parts.rend(); ++part) WinUsb_Free(part->handle);
}

bool Borrowed::Learn() {
    WINUSB_INTERFACE_HANDLE first = nullptr, next = nullptr;
    if (!WinUsb_Initialize(m_operations.file(), &first)) return false;
    m_parts.push_back({first, 0, 0});
    for (UCHAR i = 0; WinUsb_GetAssociatedInterface(first, i, &next); ++i) m_parts.push_back({next, 0, 0});
    for (Part& part : m_parts) {
        USB_INTERFACE_DESCRIPTOR about{};
        if (!WinUsb_QueryInterfaceSettings(part.handle, 0, &about)) return false;
        part.number = about.bInterfaceNumber;
        WinUsb_GetCurrentAlternateSetting(part.handle, &part.setting);
    }
    UCHAR speed = 0;
    ULONG size = sizeof speed;
    if (!WinUsb_QueryDeviceInformation(first, DEVICE_SPEED, &size, &speed)) return false;
    static constexpr std::array kSpeeds{Speed::Full, Speed::Full, Speed::High, Speed::Super};  // of WinUSB, from 1 on: that is anything up to full speed
    if (speed == 0 || speed > kSpeeds.size()) return false;
    m_speed = kSpeeds[speed - 1u];
    FindPipes();
    return true;
}

void Borrowed::FindPipes() {
    m_pipes.fill(nullptr);
    for (const Part& part : m_parts) {
        WINUSB_PIPE_INFORMATION pipe{};
        for (UCHAR i = 0; WinUsb_QueryPipe(part.handle, part.setting, i, &pipe); ++i)
            if (pipe.PipeType == UsbdPipeTypeBulk || pipe.PipeType == UsbdPipeTypeInterrupt) m_pipes[pipe.PipeId] = part.handle;
    }
}

bool Borrowed::Choose(BYTE number, BYTE setting) {
    const auto part = std::ranges::find(m_parts, number, &Part::number);
    if (part == m_parts.end() || !WinUsb_SetCurrentAlternateSetting(part->handle, setting)) return false;
    part->setting = setting;
    FindPipes();
    return true;
}

void Borrowed::Reset() {
    for (const Part& part : m_parts)
        if (part.setting) Choose(part.number, 0);
}

void Borrowed::Start(std::shared_ptr<const Transfer> transfer) {
    const BYTE endpoint = transfer->endpoint;
    if (!endpoint) return Control(std::move(transfer));
    const auto pipe = m_pipes[endpoint];
    if (!pipe) return transfer->Finish(End::Stalled, 0);
    const bool in = (endpoint & 0x80) != 0;
    const UINT32 length = transfer->length;
    m_operations.Start(std::move(transfer), in, length, [&](Operations::One& one) {
        const ULONG size = static_cast<ULONG>(one.data.size());
        return in ? WinUsb_ReadPipe(pipe, endpoint, one.data.data(), size, nullptr, &one)
                  : WinUsb_WritePipe(pipe, endpoint, one.data.data(), size, nullptr, &one);
    });
}

// Windows has configured the device and looks after its power. What the guest wants of that is agreed to
// and goes no further.
std::optional<bool> Borrowed::Settle(const Setup& setup) {
    if ((setup.type & 0x60) != 0 || setup.in()) return std::nullopt;
    const BYTE whom = setup.type & 0x1F, which = static_cast<BYTE>(setup.index);
    if (setup.request == kSetInterface) return Choose(which, static_cast<BYTE>(setup.value));
    if (setup.request == kClearFeature && whom == kToEndpoint) return (which & 0xF) == 0 || (m_pipes[which] && WinUsb_ResetPipe(m_pipes[which], which));
    return true;
}

WINUSB_INTERFACE_HANDLE Borrowed::For(const Setup& setup) const {
    const BYTE whom = setup.type & 0x1F, which = static_cast<BYTE>(setup.index);
    if (whom == kToEndpoint && m_pipes[which]) return m_pipes[which];
    if (whom != kToInterface) return m_parts.front().handle;
    const auto part = std::ranges::find(m_parts, which, &Part::number);
    return part == m_parts.end() ? m_parts.front().handle : part->handle;
}

void Borrowed::Control(std::shared_ptr<const Transfer> transfer) {
    const Setup setup = transfer->setup;
    if (const auto settled = Settle(setup)) return transfer->Finish(*settled ? End::Good : End::Stalled, 0);
    const UINT32 length = std::min<UINT32>(setup.length, transfer->length);
    m_operations.Start(std::move(transfer), setup.in(), length, [&](Operations::One& one) {
        const WINUSB_SETUP_PACKET packet{setup.type, setup.request, setup.value, setup.index, static_cast<USHORT>(length)};
        return WinUsb_ControlTransfer(For(setup), packet, one.data.data(), length, nullptr, &one);
    });
}

}  // namespace WM::Usb
