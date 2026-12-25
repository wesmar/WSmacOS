// WSmacOS © 2026 Marek Wesołowski - wesmar
// The Bluetooth of Windows as a USB adapter (Bluetooth 5.0, volume 4, part B). macOS has the driver: its
// Bluetooth service takes adapters for USB of a few makers, and has to be started again to notice one.
#pragma once
#include "support/Handle.h"
#include "usb/Gadget.h"
#include <deque>
#include <map>
#include <thread>

namespace WM::Bt { class Controller; }

namespace WM::Usb {

class Bluetooth final : public Gadget {
public:
    Bluetooth();
    ~Bluetooth() override;

    void Abort(BYTE endpoint) override;
    void Reset() override;

private:
    using Packet = std::vector<BYTE>;
    struct Way {  // to the guest
        std::deque<Packet> packets;
        std::size_t sent = 0;  // of the first
        std::deque<std::shared_ptr<const Transfer>> waiting;
    };
    struct Room {  // of the guest for data, when it asked for that to be counted
        bool counted = false;
        std::size_t most = 0, taken = 0;       // packets
        std::map<UINT16, std::size_t> holds;  // for each connection
    };

    bool Answer(const Setup& setup, std::vector<BYTE>& data) override;
    void Move(std::shared_ptr<const Transfer> transfer) override;
    void Hear(bool command, Packet packet);
    void Say(bool event, Packet packet);
    void Send(Way& way);  // with m_lock held, and the two below
    void Count(const Packet& command);
    void Release(UINT16 connection, std::size_t packets);
    void Work();

    const KernelHandle m_end{CreateEventW(nullptr, TRUE, FALSE, nullptr)}, m_asked{CreateEventW(nullptr, FALSE, FALSE, nullptr)};
    std::mutex m_lock;  // everything up to m_controller
    std::deque<std::pair<bool, Packet>> m_heard;  // whether it is a command, else data
    Packet m_data;                                // that is not complete yet
    Way m_events, m_answers;                      // answers: data
    Room m_room;
    std::unique_ptr<Bt::Controller> m_controller;  // it speaks until it is gone
    std::jthread m_worker;                         // last: it ends before the rest goes
};

}  // namespace WM::Usb
