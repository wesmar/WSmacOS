// WSmacOS © 2026 Marek Wesołowski - wesmar
// The USB controller of the machine (xHCI 1.0). macOS has a driver of its own for every controller of
// this class (AppleUSBXHCIPCI), so whatever is plugged in here needs nothing from us in the guest.
//
// Four interrupters (macOS wants three), one segment of events each, no streams, no hubs. The guest writes a doorbell, the worker
// takes the transfers from its rings and gives them to the device in the port.
#pragma once
#include "pci/Device.h"
#include "support/Common.h"
#include "support/Handle.h"
#include "usb/Peripheral.h"
#include <array>
#include <deque>
#include <optional>
#include <thread>

namespace WM::Usb {

class Controller final : public Pci::Device {
public:
    Controller();
    ~Controller() override;

    Result<> Open();
    // Plugs a device in. False when no port of its speed is free.
    bool Plug(std::shared_ptr<Peripheral> device);
    void Unplug(const Peripheral& device);

private:
    static constexpr UINT32 kSlots = 32, kEndpoints = 32;  // endpoint 1 is the control endpoint, 2n + direction the others
    static constexpr UINT32 kInterrupters = 4;
    static constexpr UINT32 kPortsEach = 4, kPorts = 2 * kPortsEach;  // of USB 2, then of USB 3

    enum class Code : BYTE;
    enum class State : BYTE { Off, Running, Halted, Stopped };  // of an endpoint, as the guest sees it

    struct Block {  // of a ring (TRB)
        UINT64 parameter = 0;
        UINT32 status = 0, control = 0;
        [[nodiscard]] UINT32 type() const noexcept { return control >> 10 & 0x3F; }
    };
    static_assert(sizeof(Block) == 16);
    struct Context {
        std::array<UINT32, 8> word{};
    };
    struct Ring {  // the place of the next block, and what its cycle bit has to be
        UINT64 at = 0;
        bool cycle = false;
    };
    struct Step {
        UINT64 at;
        Block block;
    };
    struct Job {  // a transfer that the device has
        Ring from;
        std::vector<Step> steps;
        std::shared_ptr<const Transfer> transfer;  // none: nothing to transfer
        std::optional<End> end;
        UINT32 bytes = 0;
    };
    struct Endpoint {
        State state = State::Off;
        bool steady = false;  // isochronous: an error does not halt it
        BYTE address = 0;
        Ring ring;
        std::deque<Job> jobs;
    };
    struct Interrupter {
        UINT32 control = 0, pace = 0, segments = 0;
        UINT64 table = 0, ring = 0;
        UINT64 taken = 0;  // the place the guest has read up to
        UINT32 size = 0, next = 0;
        bool cycle = true, busy = false;
        std::deque<Block> waiting;  // no room for them yet
    };
    struct Slot {
        bool enabled = false;
        UINT64 context = 0;  // where the guest reads the state of the device
        UINT32 port = 0;     // from 1 on
        std::array<Endpoint, kEndpoints> endpoints;
    };
    struct Port {
        std::shared_ptr<Peripheral> device;
        UINT32 status = 0;
    };

    UINT32 ReadRegister(UINT64 offset, bool whole) override;
    void WriteRegister(UINT64 offset, UINT32 value) override;
    void WritePart(UINT64 offset, const BYTE* value, UINT64 length) override;
    void Detached() override;
    void Reset() override;

    void Work();
    // With m_work held:
    [[nodiscard]] Pci::Memory memory() const noexcept { return {handle(), guest()}; }
    [[nodiscard]] bool running() const noexcept;
    void Clear();
    void Command(UINT32 value);
    void WritePort(UINT32 index, UINT32 value);
    void Connect(Port& port);
    void Changed(UINT32 index, UINT32 bits);
    void Gone(UINT32 number, Code code);
    void Obey();
    Code Obey(const Block& command, UINT32& slot);
    Code Address(UINT32 number, const Block& command);
    Code Configure(Slot& slot, const Block& command);
    Code Evaluate(const Slot& slot, const Block& command);
    Code Stop(UINT32 number, UINT32 index);
    Code Move(Slot& slot, UINT32 index, const Block& command);
    Code ResetDevice(Slot& slot);
    static void Open(Endpoint& endpoint, UINT32 index, const Context& context);
    void Close(Slot& slot, UINT32 index);
    void Forget(Slot& slot);
    void Abandon(Slot& slot, UINT32 index);
    bool Settle();
    void Serve(UINT32 slot, UINT32 index);
    [[nodiscard]] std::optional<Block> Next(Ring& ring) const;
    [[nodiscard]] std::optional<Job> Take(UINT32 slot, UINT32 index);
    void Tell(UINT32 slot, UINT32 index, const Job& job, Code code);
    void Show(const Slot& slot, UINT32 index);
    void Post(const Block& event, UINT32 target = 0);
    void Flush(UINT32 target);
    void Deliver();
    [[nodiscard]] UINT32 ReadInterrupter(const Interrupter& events, UINT64 offset) const;
    void WriteInterrupter(UINT32 number, UINT64 offset, UINT32 value);
    [[nodiscard]] Peripheral* DeviceOf(const Slot& slot) const noexcept;

    KernelHandle m_end, m_rung, m_wraps;  // the last: the clock of the bus starts again at 0
    const std::shared_ptr<Ended> m_ended = std::make_shared<Ended>();
    std::array<std::atomic<UINT32>, kSlots + 1> m_bells{};  // the doorbells that rang, a bit for each endpoint

    std::mutex m_work;  // everything below
    UINT32 m_command = 0, m_status = 0, m_notices = 0, m_config = 0;
    UINT64 m_contexts = 0;  // the table of the slots
    Ring m_commands;
    bool m_obeying = false;
    std::array<Interrupter, kInterrupters> m_interrupters;
    LARGE_INTEGER m_started{};  // the clock of the bus
    std::uint64_t m_number = 0;
    std::array<Slot, kSlots + 1> m_slots;
    std::array<Port, kPorts> m_ports;
    std::jthread m_worker;
};

}  // namespace WM::Usb
