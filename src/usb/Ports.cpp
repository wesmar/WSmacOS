// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "usb/Ports.h"
#include <algorithm>
#include <cstring>

namespace WM::Usb {
namespace {

FileHandle OpenDevice(const std::wstring& path) {
    return FileHandle(
        CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr));
}

BOOL Exchange(HANDLE file, bool in, Operations::One& one) {
    const DWORD size = static_cast<DWORD>(one.data.size());
    return in ? ReadFile(file, one.data.data(), size, nullptr, &one) : WriteFile(file, one.data.data(), size, nullptr, &one);
}

// ---- The serial port ----

constexpr BYTE kFromGuest = 0x01, kToGuest = 0x82, kLines = 0x83;  // its endpoints
enum SerialRequest : BYTE { kSetCoding = 0x20, kGetCoding, kSetLines, kBreak };

#pragma pack(push, 1)
struct Coding {  // of a serial line, in the words of CDC; the numbers are those of Windows
    UINT32 rate;
    BYTE stop, parity, bits;
};
#pragma pack(pop)
static_assert(sizeof(Coding) == 7);

// ---- The security key ----

constexpr UINT32 kReport = 64;
constexpr BYTE kKeyOut = 0x01, kKeyIn = 0x82;
constexpr BYTE kReportKind = 0x22;

constexpr std::array<BYTE, 34> kReports{0x06, 0xD0, 0xF1, 0x09, 0x01, 0xA1, 0x01, 0x09, 0x20, 0x15, 0x00, 0x26, 0xFF, 0x00, 0x75, 0x08, 0x95, kReport,
                                        0x81, 0x02, 0x09, 0x21, 0x15, 0x00, 0x26, 0xFF, 0x00, 0x75, 0x08, 0x95, kReport, 0x91, 0x02, 0xC0};

}  // namespace

std::shared_ptr<SerialPort> SerialPort::Open(const std::wstring& path, const Maker& maker) {
    FileHandle file = OpenDevice(path);
    if (!file) return nullptr;
    std::shared_ptr<SerialPort> port(new SerialPort(std::move(file), maker));
    const HANDLE open = port->m_operations.file();
    if (!port->m_operations || !GetCommState(open, &port->m_was) || !GetCommTimeouts(open, &port->m_waits)) return nullptr;
    COMMTIMEOUTS waits{.ReadIntervalTimeout = 2};  // a read ends 2 ms after the last byte, but not before the first
    return SetCommTimeouts(open, &waits) ? port : nullptr;
}

SerialPort::SerialPort(FileHandle file, const Maker& maker) : m_operations(std::move(file)) {
    std::vector<BYTE> all;
    Append(all, {9, 4, 0, 0, 1, 2, 2, 1, 0});                                         // control: a modem
    Append(all, {5, 0x24, 0, 0x10, 1, 5, 0x24, 1, 0, 1, 4, 0x24, 2, 6, 5, 0x24, 6, 0, 1});  // with a line coding and a break
    AppendPipe(all, kLines, 3, 16, 8);
    Append(all, {9, 4, 1, 0, 2, 0x0A, 0, 0, 0});  // data
    AppendPipe(all, kFromGuest, 2, 1024);
    AppendPipe(all, kToGuest, 2, 1024);
    Describe({.vendor = maker.vendor, .product = maker.product, .kind = {2, 0, 0}, .configuration = std::move(all), .interfaces = 2, .name = maker.name});
}

SerialPort::~SerialPort() {
    m_operations.AbortAll();
    SetCommState(m_operations.file(), &m_was);
    SetCommTimeouts(m_operations.file(), &m_waits);
}

void SerialPort::Reset() {
    const std::scoped_lock guard(m_lock);
    m_listening.reset();
    m_told = false;
    Gadget::Reset();
}

void SerialPort::Abort(BYTE endpoint) {
    m_operations.Abort(endpoint);
    const std::scoped_lock guard(m_lock);
    if (endpoint == kLines) m_listening.reset();
}

bool SerialPort::Answer(const Setup& setup, std::vector<BYTE>& data) {
    const HANDLE port = m_operations.file();
    DCB state{.DCBlength = sizeof(DCB)};
    if ((setup.type & 0x60) != 0x20 || !GetCommState(port, &state)) return false;
    switch (setup.request) {
    case kGetCoding: {
        const Coding coding{state.BaudRate, state.StopBits, state.Parity, state.ByteSize};
        data.resize(std::min(data.size(), sizeof coding));
        std::memcpy(data.data(), &coding, data.size());
        return true;
    }
    case kSetCoding: {
        Coding coding{};
        if (data.size() < sizeof coding) return false;
        std::memcpy(&coding, data.data(), sizeof coding);
        state.BaudRate = coding.rate;
        state.StopBits = coding.stop;
        state.Parity = coding.parity;
        state.ByteSize = coding.bits;
        state.fParity = coding.parity != NOPARITY;
        state.fBinary = TRUE;  // every byte passes, and nobody but macOS holds up the line
        state.fOutX = state.fInX = state.fNull = state.fOutxCtsFlow = state.fOutxDsrFlow = state.fAbortOnError = FALSE;
        return SetCommState(port, &state) != FALSE;
    }
    case kSetLines: return EscapeCommFunction(port, setup.value & 1 ? SETDTR : CLRDTR) && EscapeCommFunction(port, setup.value & 2 ? SETRTS : CLRRTS);
    case kBreak: return (setup.value ? SetCommBreak(port) : ClearCommBreak(port)) != FALSE;
    default: return false;
    }
}

void SerialPort::Move(std::shared_ptr<const Transfer> transfer) {
    const BYTE endpoint = transfer->endpoint;
    if (endpoint == kLines) {
        const std::scoped_lock guard(m_lock);
        if (std::exchange(m_told, true)) return void(m_listening = std::move(transfer));
        DWORD lines = 0;
        GetCommModemStatus(m_operations.file(), &lines);
        const std::array<BYTE, 10> news{0xA1, 0x20, 0, 0, 0, 0, 2, 0, static_cast<BYTE>((lines & MS_RLSD_ON ? 1 : 0) | (lines & MS_DSR_ON ? 2 : 0)), 0};
        const UINT32 size = std::min(transfer->length, static_cast<UINT32>(news.size()));
        return transfer->Finish(transfer->Write(0, news.data(), size) ? End::Good : End::Broken, size);
    }
    if (endpoint != kFromGuest && endpoint != kToGuest) return transfer->Finish(End::Stalled, 0);
    const UINT32 length = transfer->length;
    if (length == 0) return transfer->Finish(End::Good, 0);
    m_operations.Start(
        std::move(transfer), endpoint == kToGuest, length, [&](Operations::One& one) { return Exchange(m_operations.file(), endpoint == kToGuest, one); });
}

std::shared_ptr<SecurityKey> SecurityKey::Open(const std::wstring& path, const Maker& maker) {
    FileHandle file = OpenDevice(path);
    if (!file) return nullptr;
    std::shared_ptr<SecurityKey> key(new SecurityKey(std::move(file), maker));
    return key->m_operations ? key : nullptr;
}

// Windows puts the number of the report in front of each: 0, as there is only one.
SecurityKey::SecurityKey(FileHandle file, const Maker& maker) : m_operations(std::move(file), 1) {
    std::vector<BYTE> all;
    Append(all, {9, 4, 0, 0, 2, 3, 0, 0, 0});
    Append(all, {9, 0x21, 0x11, 1, 0, 1, kReportKind, static_cast<int>(kReports.size()), 0});
    AppendPipe(all, kKeyOut, 3, kReport, 4);
    AppendPipe(all, kKeyIn, 3, kReport, 4);
    Describe({.vendor = maker.vendor, .product = maker.product, .kind = {0, 0, 0}, .configuration = std::move(all), .interfaces = 1, .name = maker.name});
}

bool SecurityKey::Answer(const Setup& setup, std::vector<BYTE>& data) {
    constexpr BYTE kGetDescriptor = 6, kSetIdle = 10;
    if (setup.type == 0x81 && setup.request == kGetDescriptor && setup.value >> 8 == kReportKind) {
        data.assign(kReports.begin(), kReports.begin() + std::min(data.size(), kReports.size()));
        return true;
    }
    return setup.type == 0x21 && setup.request == kSetIdle;
}

void SecurityKey::Move(std::shared_ptr<const Transfer> transfer) {
    const bool in = transfer->endpoint == kKeyIn;
    if ((!in && transfer->endpoint != kKeyOut) || transfer->length < kReport) return transfer->Finish(End::Stalled, 0);
    m_operations.Start(std::move(transfer), in, kReport, [&](Operations::One& one) { return Exchange(m_operations.file(), in, one); });
}

}  // namespace WM::Usb
