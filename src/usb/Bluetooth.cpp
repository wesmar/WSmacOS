// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "usb/Bluetooth.h"
#include "bluetooth/HciController.h"
#include "bluetooth/Log.h"
#include "bluetooth/Scanner.h"
#include <algorithm>
#include <iterator>

namespace WM::Usb {
namespace {

constexpr BYTE kEvents = 0x81, kDataOut = 0x02, kDataIn = 0x82, kVoiceOut = 0x03, kVoiceIn = 0x83;  // the endpoints
constexpr std::size_t kDataHeader = 4, kMostReports = 128, kAll = ~std::size_t{0};
constexpr UINT16 kReset = 0x0C03, kCountRoom = 0x0C31, kRoom = 0x0C33, kRoomAgain = 0x0C35;  // commands
constexpr BYTE kDisconnected = 0x05;                                                          // an event

UINT16 Number(const std::vector<BYTE>& packet, std::size_t at) {
    return at + 1 < packet.size() ? static_cast<UINT16>(packet[at] | packet[at + 1] << 8) : UINT16{0};
}

// What was heard on the air. While the guest is behind, the oldest are dropped: they are lossy anyway.
bool IsReport(const std::vector<BYTE>& event) {
    return event.size() > 2 && event[0] == Bt::Hci::kEvtLeMeta &&
           (event[2] == Bt::Hci::kLeAdvertisingReport || event[2] == Bt::Hci::kLeExtendedAdvertisingReport);
}

// The answer to a command that begins or ends the listening: a controller reports nothing from before it.
bool EndsReports(const std::vector<BYTE>& event) {
    return event.size() > 4 && event[0] == Bt::Hci::kEvtCommandComplete && (event[3] == 0x0C || event[3] == 0x42) && event[4] == 0x20;
}

}  // namespace

Bluetooth::Bluetooth()
    : m_controller(
          std::make_unique<Bt::Controller>(
              [this](Bt::Hci::PacketType type, std::vector<BYTE> packet) { Say(type == Bt::Hci::PacketType::Event, std::move(packet)); },
              Bt::Scanner::AdapterAddress())) {
    constexpr BYTE kWireless = 0xE0;
    std::vector<BYTE> all;
    Append(all, {9, 4, 0, 0, 3, kWireless, 1, 1, 0});
    AppendPipe(all, kEvents, 3, 64, 1);
    AppendPipe(all, kDataOut, 2, 1024);
    AppendPipe(all, kDataIn, 2, 1024);
    // Voice, which stays with Windows. macOS takes no adapter without all the settings that the standard has for it.
    constexpr UINT16 kVoice[]{0, 9, 17, 25, 33, 49};
    for (BYTE setting = 0; setting < std::size(kVoice); ++setting) {
        Append(all, {9, 4, 1, setting, 2, kWireless, 1, 1, 0});
        AppendPipe(all, kVoiceOut, 1, kVoice[setting], 1);
        AppendPipe(all, kVoiceIn, 1, kVoice[setting], 1);
    }
    // The numbers of the adapter that virtual machines show since long: macOS takes no others than those it knows.
    Describe({.vendor = 0x0A12, .product = 0x0001, .kind = {kWireless, 1, 1}, .configuration = std::move(all), .interfaces = 2, .name = L"WSmacOS Bluetooth"});
    m_worker = std::jthread([this] { Work(); });
}

Bluetooth::~Bluetooth() {
    SetEvent(m_end.get());
    m_worker.join();
    m_controller.reset();
}

bool Bluetooth::Answer(const Setup& setup, std::vector<BYTE>& data) {
    if (setup.in()) return false;
    Hear(true, data);
    return true;
}

void Bluetooth::Reset() {
    for (const BYTE pipe : {kEvents, kDataIn}) Abort(pipe);
    {
        const std::scoped_lock guard(m_lock);
        m_heard.clear();
        m_data.clear();
        for (Way* way : {&m_events, &m_answers}) {
            way->packets.clear();
            way->sent = 0;
        }
    }
    Hear(true, {0x03, 0x0C, 0});  // its own reset: whoever comes next finds nobody connected
    Gadget::Reset();
}

void Bluetooth::Abort(BYTE endpoint) {
    const std::scoped_lock guard(m_lock);
    if (endpoint == kEvents) m_events.waiting.clear();
    if (endpoint == kDataIn) m_answers.waiting.clear();
}

void Bluetooth::Move(std::shared_ptr<const Transfer> transfer) {
    if (transfer->endpoint == kEvents || transfer->endpoint == kDataIn) {
        const std::scoped_lock guard(m_lock);
        Way& way = transfer->endpoint == kEvents ? m_events : m_answers;
        way.waiting.push_back(std::move(transfer));
        return Send(way);
    }
    if (transfer->endpoint != kDataOut) return transfer->Finish(End::Stalled, 0);
    Packet part(std::min(transfer->length, 0x1'0000u));
    if (!part.empty() && !transfer->Read(0, part.data(), static_cast<UINT32>(part.size()))) return transfer->Finish(End::Broken, 0);
    std::vector<Packet> complete;
    {
        const std::scoped_lock guard(m_lock);
        m_data.append_range(part);
        while (m_data.size() >= kDataHeader) {
            const auto end = kDataHeader + (m_data[2] | m_data[3] << 8);
            if (m_data.size() < end) break;
            const auto next = m_data.begin() + static_cast<std::ptrdiff_t>(end);
            complete.emplace_back(m_data.begin(), next);
            m_data.erase(m_data.begin(), next);
        }
    }
    for (Packet& packet : complete) Hear(false, std::move(packet));
    transfer->Finish(End::Good, transfer->length);
}

void Bluetooth::Hear(bool command, Packet packet) {
    {
        const std::scoped_lock guard(m_lock);
        if (command) Count(packet);
        m_heard.emplace_back(command, std::move(packet));
    }
    SetEvent(m_asked.get());
}

void Bluetooth::Say(bool event, Packet packet) {
    const std::scoped_lock guard(m_lock);
    Way& way = event ? m_events : m_answers;
    const auto dropped = [&](std::size_t most) {
        for (std::size_t reports = static_cast<std::size_t>(std::ranges::count_if(way.packets, IsReport)); reports > most; --reports) {
            const auto oldest = std::find_if(way.packets.begin() + (way.sent ? 1 : 0), way.packets.end(), IsReport);
            if (oldest == way.packets.end()) return;
            way.packets.erase(oldest);
        }
    };
    if (event && EndsReports(packet)) dropped(0);
    else if (event && IsReport(packet)) dropped(kMostReports - 1);
    // What the guest held of a connection that is gone, it has thrown away.
    if (event && packet.size() > 4 && packet[0] == kDisconnected && packet[2] == 0) {
        Release(Number(packet, 3), kAll);
        Send(m_answers);
    }
    way.packets.push_back(std::move(packet));
    Send(way);
}

// Controller to host flow control (Bluetooth 5.0, volume 2, part E, 4.2).
void Bluetooth::Count(const Packet& command) {
    constexpr std::size_t kParameters = 3;
    switch (Number(command, 0)) {
    case kReset: m_room = {}; break;
    case kRoom: m_room.most = Number(command, kParameters + 3); break;
    case kCountRoom:
        m_room.counted = command.size() > kParameters && (command[kParameters] & 1) && m_room.most;
        break;
    case kRoomAgain:
        for (std::size_t at = kParameters + 1; at + 3 < command.size(); at += 4) Release(Number(command, at), Number(command, at + 2));
        break;
    default: return;
    }
    Send(m_answers);
}

void Bluetooth::Release(UINT16 connection, std::size_t packets) {
    const auto held = m_room.holds.find(connection & 0x0FFF);
    if (held == m_room.holds.end()) return;
    packets = std::min(packets, held->second);
    m_room.taken -= packets;
    if (!(held->second -= packets)) m_room.holds.erase(held);
}

void Bluetooth::Send(Way& way) {
    while (!way.packets.empty() && !way.waiting.empty()) {
        const Packet& packet = way.packets.front();
        if (&way == &m_answers && !way.sent && m_room.counted) {
            if (m_room.taken >= m_room.most) return;
            ++m_room.taken;
            ++m_room.holds[Number(packet, 0) & 0x0FFF];
        }
        const auto transfer = std::move(way.waiting.front());
        way.waiting.pop_front();
        const UINT32 part = static_cast<UINT32>(std::min<std::size_t>(transfer->length, packet.size() - way.sent));
        const bool written = transfer->Write(0, packet.data() + way.sent, part);
        transfer->Finish(written ? End::Good : End::Broken, written ? part : 0);
        if ((way.sent += part) < packet.size()) continue;
        way.packets.pop_front();
        way.sent = 0;
    }
}

void Bluetooth::Work() {
    const HANDLE waits[]{m_end.get(), m_asked.get()};
    while (WaitForMultipleObjects(static_cast<DWORD>(std::size(waits)), waits, FALSE, INFINITE) == WAIT_OBJECT_0 + 1)
        for (;;) {
            std::pair<bool, Packet> next;
            {
                const std::scoped_lock guard(m_lock);
                if (m_heard.empty()) break;
                next = std::move(m_heard.front());
                m_heard.pop_front();
            }
            const auto& [command, packet] = next;
            const ULONGLONG started = GetTickCount64();
            if (command) m_controller->OnCommand(packet);
            else m_controller->OnAcl(packet);
            // macOS gives a command a few seconds before it starts its service again.
            if (const ULONGLONG took = GetTickCount64() - started; took >= 200 && packet.size() >= 2)
                Bt::Log("hci: {} 0x{:04X} took {} ms", command ? "command" : "data for", packet[0] | packet[1] << 8, took);
        }
}

}  // namespace WM::Usb
