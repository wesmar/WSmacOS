// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "usb/Controller.h"
#include "support/Text.h"
#include <algorithm>
#include <cstring>
#include <iterator>
#include <utility>

namespace WM::Usb {
namespace {

// What xHCI calls a block of a ring (TRB), by its type.
enum BlockType : UINT32 {
    kNormal = 1, kSetupStage, kDataStage, kStatusStage, kIsochronous, kLink, kEventData, kNoOperation,
    kEnableSlot, kDisableSlot, kAddressDevice, kConfigureEndpoint, kEvaluateContext, kResetEndpoint, kStopEndpoint, kSetDequeue, kResetDevice,
    kNoCommand = 23, kTransferEvent = 32, kCommandEvent, kPortEvent, kWrapEvent = 39
};

// Its control word, beside the type.
constexpr UINT32 kCycle = 1, kToggle = 1 << 1, kOnShort = 1 << 2, kIsEventData = 1 << 2, kChain = 1 << 4, kTell = 1 << 5, kImmediate = 1 << 6,
                 kOnlyContext = 1 << 9;
constexpr UINT32 kBytes = 0x1FFFF;  // of its status word
constexpr UINT32 kSize = 16;

// The registers, all in BAR0 below the table of interrupts.
constexpr UINT32 kOperational = 0x40, kExtended = 0x500, kRuntime = 0x600, kDoorbells = 0x700;
constexpr UINT64 kCommand = kOperational, kStatus = kOperational + 0x04, kPageSize = kOperational + 0x08, kNotices = kOperational + 0x14,
                 kCommandRing = kOperational + 0x18, kContexts = kOperational + 0x30, kConfig = kOperational + 0x38, kPortSet = kOperational + 0x400;
constexpr UINT64 kClock = kRuntime, kSets = kRuntime + 0x20, kSet = 0x20;  // a set for each interrupter:
constexpr UINT64 kControl = 0x00, kPace = 0x04, kSegments = 0x08, kEventTable = 0x10, kTaken = 0x18;

// USBCMD and USBSTS.
constexpr UINT32 kRun = 1, kRestart = 1 << 1, kInterrupts = 1 << 2, kHostErrors = 1 << 3, kSave = 1 << 8, kRestore = 1 << 9, kTellWraps = 1 << 10;
constexpr UINT32 kHalted = 1, kEvent = 1 << 3, kPortChange = 1 << 4, kNotRestored = 1 << 10;
// IMAN and the low bits of ERDP.
constexpr UINT32 kEventWaits = 1, kEnabled = 1 << 1, kBusy = 1 << 3;
// PORTSC.
constexpr UINT32 kConnected = 1, kPortOn = 1 << 1, kPortReset = 1 << 4, kPower = 1 << 9, kSpeedShift = 10, kLinkShift = 5, kLinkBits = 0xF << kLinkShift,
                 kLinkWrite = 1 << 16, kConnectChange = 1 << 17, kWarmChange = 1 << 19, kResetChange = 1 << 21, kLinkChange = 1 << 22, kChanges = 0x7F << 17,
                 kWakes = 7 << 25, kWarmReset = 1u << 31;
enum Link : UINT32 { kActive = 0, kSuspended = 3, kWaiting = 5, kPolling = 7 };

// CRCR: the ring is stopped or aborted; it runs.
constexpr UINT32 kStopRing = 1 << 1, kAbortRing = 1 << 2, kRingRuns = 1 << 3;

// States of a slot, in its context.
constexpr UINT32 kDefault = 1, kAddressed = 2, kConfigured = 3, kSlotStateShift = 27;

constexpr UINT32 kContextSize = 32;
constexpr UINT32 kClockBits = 0x3FFF;                // the clock of the bus counts eighths of a millisecond
constexpr LONG kWrapMs = (kClockBits + 1) / 8;
constexpr std::size_t kAtOnce = 64, kMostSteps = 1024;  // transfers that a device has of one endpoint; blocks of a transfer

// Behind the other capabilities of the device, at 0x60: made for USB 3.0, and the usual length of a frame.
constexpr std::array<UINT32, 6> kCapabilities{0x0004'0009, 0, 0, 0, 0, 0x0000'2030};

constexpr Pci::Identity kIdentity{
    .emulator = {0x7d6f3c52, 0x5553, 0x4b1e, {0x9a, 0x31, 0x57, 0x53, 0x6d, 0x61, 0x63, 0x0a}},
    .instance = {0x7d6f3c52, 0x5553, 0x4b2a, {0x9a, 0x31, 0x57, 0x53, 0x6d, 0x61, 0x63, 0x0a}},
    .ids =
        {.VendorID = 0x1234,
         .DeviceID = 0x5553,
         .RevisionID = 1,
         .ProgIf = 0x30,
         .SubClass = 0x03,
         .BaseClass = 0x0C,
         .SubVendorID = 0x1234,
         .SubSystemID = 0x5553},
    .bars = {0xFFFFF000u},
    .capabilities = kCapabilities,
    .vectors = Pci::kMostVectors};

}  // namespace

enum class Controller::Code : BYTE {
    Good = 1,
    Broken = 4,
    BadBlock = 5,
    NoSlots = 9,
    SlotOff = 11,
    EndpointOff = 12,
    Short = 13,
    BadParameter = 17,
    BadState = 19,
    RingStopped = 24,
    Stopped = 26
};

Controller::Controller() : Device(kIdentity) { Clear(); }

Controller::~Controller() {
    if (m_end) SetEvent(m_end.get());
}

Result<> Controller::Open() {
    m_end.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    m_rung.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    m_wraps.reset(CreateWaitableTimerW(nullptr, FALSE, nullptr));
    if (!m_end || !m_rung || !m_wraps) return Fail(ErrorText(Text::Get(IDS_ERR_DEVICE), GetLastError()));
    {
        const std::scoped_lock guard(m_ended->lock);
        m_ended->event = m_rung.get();
    }
    m_worker = std::jthread([this] { Work(); });
    return {};
}

bool Controller::running() const noexcept { return (m_command & kRun) != 0; }

// ---- What is plugged in ----

bool Controller::Plug(std::shared_ptr<Peripheral> device) {
    const std::scoped_lock guard(m_work);
    const UINT32 first = device->speed() == Speed::Super ? kPortsEach : 0;
    for (UINT32 i = first; i < first + kPortsEach; ++i) {
        if (m_ports[i].device) continue;
        m_ports[i].device = std::move(device);
        Connect(m_ports[i]);
        Changed(i, kConnectChange);
        return true;
    }
    return false;
}

void Controller::Unplug(const Peripheral& device) {
    std::shared_ptr<Peripheral> last;  // it goes without the lock
    const std::scoped_lock guard(m_work);
    for (UINT32 i = 0; i < kPorts; ++i) {
        if (m_ports[i].device.get() != &device) continue;
        for (UINT32 number = 1; number <= kSlots; ++number)
            if (m_slots[number].port == i + 1) Gone(number, Code::Broken);
        last = std::exchange(m_ports[i].device, nullptr);
        Connect(m_ports[i]);
        Changed(i, kConnectChange);
        return;
    }
}

// The device of a slot was pulled out: what it had to do has failed.
void Controller::Gone(UINT32 number, Code code) {
    Slot& slot = m_slots[number];
    for (UINT32 index = 1; index < kEndpoints; ++index) {
        Endpoint& endpoint = slot.endpoints[index];
        if (endpoint.jobs.empty()) continue;
        const Job first = std::move(endpoint.jobs.front());
        Abandon(slot, index);
        Tell(number, index, first, code);
        endpoint.ring = first.from;
        endpoint.state = State::Halted;
        Show(slot, index);
    }
    slot.port = 0;
}

void Controller::Connect(Port& port) {
    port.status = kPower;
    if (!port.device) port.status |= kWaiting << kLinkShift;
    else if (const Speed speed = port.device->speed(); speed == Speed::Super) port.status |= kConnected | kPortOn | static_cast<UINT32>(speed) << kSpeedShift;
    else port.status |= kConnected | kPolling << kLinkShift | static_cast<UINT32>(speed) << kSpeedShift;  // on after its first reset
}

void Controller::Changed(UINT32 index, UINT32 bits) {
    UINT32& status = m_ports[index].status;
    if ((status & bits) == bits) return;
    status |= bits;
    if (!running()) return;
    m_status |= kPortChange;
    Post({static_cast<UINT64>(index + 1) << 24, static_cast<UINT32>(Code::Good) << 24, kPortEvent << 10});
}

void Controller::WritePort(UINT32 index, UINT32 value) {
    Port& port = m_ports[index];
    if (value & (kPortReset | kWarmReset)) {
        if (!port.device) return;
        port.device->Reset();
        port.status = (port.status & ~kLinkBits) | kPortOn;
        return Changed(index, value & kWarmReset ? kResetChange | kWarmChange : kResetChange);
    }
    port.status = (port.status & ~(value & kChanges) & ~kWakes) | (value & kWakes);
    if (!(value & kLinkWrite)) return;
    const UINT32 link = (port.status & kLinkBits) >> kLinkShift, wanted = (value & kLinkBits) >> kLinkShift;
    if (wanted == kActive && link != kActive) {
        port.status &= ~kLinkBits;
        Changed(index, kLinkChange);
    } else if (wanted == kSuspended && link < kSuspended) {
        port.status = (port.status & ~kLinkBits) | kSuspended << kLinkShift;
    }
}

// ---- Registers ----

UINT32 Controller::ReadRegister(UINT64 offset, bool) {
    // The two kinds of ports: revision, "USB ", the first port and their number.
    constexpr std::array<UINT32, 8> kProtocols{
        0x0200'0402, 0x2042'5355, 1 | kPortsEach << 8, 0, 0x0300'0002, 0x2042'5355, (1 + kPortsEach) | kPortsEach << 8, 0};
    switch (offset) {
    case 0x00: return 0x0100'0000 | kOperational;  // version 1.0
    case 0x04: return kSlots | kInterrupters << 8 | kPorts << 24;
    case 0x08: return 0x0F;                      // a transfer may come up to 7 frames before its time; one segment of events, no scratchpad
    case 0x10: return kExtended / 4 << 16 | 1;  // addresses of 64 bits
    case 0x14: return kDoorbells;
    case 0x18: return kRuntime;
    default: break;
    }
    if (offset < kOperational) return 0;
    if (offset >= kExtended && offset < kExtended + sizeof kProtocols) return kProtocols[static_cast<std::size_t>(offset - kExtended) / 4];

    const std::scoped_lock guard(m_work);
    if (offset >= kPortSet && offset < kPortSet + 16 * kPorts) return offset % 16 == 0 ? m_ports[static_cast<std::size_t>(offset - kPortSet) / 16].status : 0;
    if (offset >= kSets && offset < kSets + kSet * kInterrupters)
        return ReadInterrupter(m_interrupters[static_cast<std::size_t>((offset - kSets) / kSet)], (offset - kSets) % kSet);
    switch (offset) {
    case kCommand: return m_command;
    case kStatus: return m_status;
    case kPageSize: return 1;  // 4 KiB
    case kNotices: return m_notices;
    case kCommandRing: return m_obeying ? kRingRuns : 0;
    case kContexts: return static_cast<UINT32>(m_contexts);
    case kContexts + 4: return static_cast<UINT32>(m_contexts >> 32);
    case kConfig: return m_config;
    case kClock: {
        if (!running()) return 0;
        LARGE_INTEGER now{}, second{};
        QueryPerformanceCounter(&now);
        QueryPerformanceFrequency(&second);
        return static_cast<UINT32>((now.QuadPart - m_started.QuadPart) * 8000 / second.QuadPart) & kClockBits;
    }
    default: return 0;
    }
}

UINT32 Controller::ReadInterrupter(const Interrupter& events, UINT64 offset) const {
    switch (offset) {
    case kControl: return events.control;
    case kPace: return events.pace;
    case kSegments: return events.segments;
    case kEventTable: return static_cast<UINT32>(events.table);
    case kEventTable + 4: return static_cast<UINT32>(events.table >> 32);
    case kTaken: return static_cast<UINT32>(events.taken) | (events.busy ? kBusy : 0);
    case kTaken + 4: return static_cast<UINT32>(events.taken >> 32);
    default: return 0;
    }
}

void Controller::WritePart(UINT64 offset, const BYTE* value, UINT64 length) {
    if (length != 8 || offset % 4) return;
    std::array<UINT32, 2> words{};
    std::memcpy(words.data(), value, sizeof words);
    WriteRegister(offset, words[0]);
    WriteRegister(offset + 4, words[1]);
}

void Controller::WriteRegister(UINT64 offset, UINT32 value) {
    if (offset >= kDoorbells) {  // the worker may hold the lock, and a processor of the guest waits here
        if (const auto number = static_cast<std::size_t>(offset - kDoorbells) / 4; number <= kSlots) {
            m_bells[number] |= 1u << (value & 31);
            SetEvent(m_rung.get());
        }
        return;
    }
    const std::scoped_lock guard(m_work);
    if (offset >= kPortSet && offset < kPortSet + 16 * kPorts) {
        if (offset % 16 == 0) WritePort(static_cast<UINT32>(offset - kPortSet) / 16, value);
        return;
    }
    if (offset >= kSets && offset < kSets + kSet * kInterrupters)
        return WriteInterrupter(static_cast<UINT32>((offset - kSets) / kSet), (offset - kSets) % kSet, value);
    switch (offset) {
    case kCommand: Command(value); break;
    case kStatus: m_status &= ~(value & (kEvent | kPortChange | kNotRestored)); break;
    case kNotices: m_notices = value & 0xFFFF; break;
    case kCommandRing:
        if (m_obeying && value & (kStopRing | kAbortRing)) {
            m_obeying = false;
            Post({m_commands.at, static_cast<UINT32>(Code::RingStopped) << 24, kCommandEvent << 10});
        } else if (!m_obeying) {
            Pci::SetHalf(m_commands.at, false, value & ~0x3Fu);
            m_commands.cycle = value & 1;
        }
        break;
    case kCommandRing + 4:
        if (!m_obeying) Pci::SetHalf(m_commands.at, true, value);
        break;
    case kContexts: case kContexts + 4: Pci::SetHalf(m_contexts, offset != kContexts, offset == kContexts ? value & ~0x3Fu : value); break;
    case kConfig: m_config = value & 0xFF; break;
    default: break;
    }
}

void Controller::WriteInterrupter(UINT32 number, UINT64 offset, UINT32 value) {
    Interrupter& events = m_interrupters[number];
    switch (offset) {
    case kControl:
        events.control = (events.control & kEventWaits & ~value) | (value & kEnabled);
        Deliver();
        break;
    case kPace: events.pace = value; break;
    case kSegments: events.segments = value & 0xFFFF; break;
    case kEventTable: Pci::SetHalf(events.table, false, value & ~0x3Fu); break;
    case kEventTable + 4: {  // the last part of it: the ring begins anew
        Pci::SetHalf(events.table, true, value);
        struct {
            UINT64 at;
            UINT32 size, reserved;
        } segment{};
        const bool given = events.segments == 1 && memory().Read(events.table, &segment, sizeof segment) && segment.size >= 16 && segment.size <= 4096;
        events.ring = given ? segment.at & ~0x3Full : 0;
        events.size = segment.size;
        events.next = 0;
        events.cycle = true;
        events.waiting.clear();
        break;
    }
    case kTaken:
        Pci::SetHalf(events.taken, false, value & ~0xFu);
        if (value & kBusy) events.busy = false;
        Flush(number);
        break;
    case kTaken + 4: Pci::SetHalf(events.taken, true, value); break;
    default: break;
    }
}

void Controller::Command(UINT32 value) {
    if (value & kRestart) return Clear();
    const bool runs = value & kRun, ran = running(), wraps = value & kTellWraps;
    if (runs && !ran) {
        m_status &= ~kHalted;
        QueryPerformanceCounter(&m_started);
        SetEvent(m_rung.get());
    } else if (!runs) {
        m_status |= kHalted;
        m_obeying = false;
    }
    if (value & kSave) m_status &= ~kNotRestored;
    if (value & kRestore) m_status |= kNotRestored;  // nothing was kept: the guest sets everything anew
    if (runs && wraps && !(ran && m_command & kTellWraps)) {
        LARGE_INTEGER first{};
        first.QuadPart = -10'000ll * kWrapMs;
        SetWaitableTimer(m_wraps.get(), &first, kWrapMs, nullptr, nullptr, FALSE);
    } else if (!runs || !wraps) {
        CancelWaitableTimer(m_wraps.get());
    }
    m_command = value & (kRun | kInterrupts | kHostErrors | kTellWraps);
    Deliver();
}

void Controller::Clear() {
    for (Slot& slot : m_slots) Forget(slot);
    for (auto& bells : m_bells) bells = 0;
    if (m_wraps) CancelWaitableTimer(m_wraps.get());
    m_command = m_notices = m_config = 0;
    m_status = kHalted;
    m_contexts = 0;
    m_commands = {};
    m_obeying = false;
    m_interrupters = {};
    for (Port& port : m_ports) {
        Connect(port);
        if (port.device) port.status |= kConnectChange;
    }
}

void Controller::Detached() {
    const std::scoped_lock guard(m_work);
    Clear();
}

void Controller::Reset() {
    const std::scoped_lock guard(m_work);
    Clear();
}

// ---- Events ----

void Controller::Post(const Block& event, UINT32 target) {
    if (target >= kInterrupters || !m_interrupters[target].ring) return;
    m_interrupters[target].waiting.push_back(event);
    Flush(target);
}

// The guest has read up to `taken`; one place always stays empty, or a full ring would look like an empty one.
void Controller::Flush(UINT32 target) {
    Interrupter& events = m_interrupters[target];
    if (!events.ring) return;
    const UINT32 taken = (static_cast<UINT32>(events.taken) - static_cast<UINT32>(events.ring)) / kSize;
    while (!events.waiting.empty() && (events.next + 1) % events.size != taken) {
        Block event = events.waiting.front();
        events.waiting.pop_front();
        event.control = (event.control & ~kCycle) | (events.cycle ? kCycle : 0);
        const UINT64 at = events.ring + static_cast<UINT64>(events.next) * kSize;
        // The word with the cycle bit goes last: it tells the guest that the event is there.
        if (memory().Write(at, &event, offsetof(Block, control))) memory().Write(at + offsetof(Block, control), &event.control, sizeof event.control);
        if (++events.next == events.size) {
            events.next = 0;
            events.cycle = !events.cycle;
        }
    }
    if (events.next == taken) return;
    m_status |= kEvent;
    events.control |= kEventWaits;
    if (!std::exchange(events.busy, true)) Deliver();  // else it is still reading, and sees this one too
}

void Controller::Deliver() {
    if (!(m_command & kInterrupts)) return;
    for (UINT32 i = 0; i < kInterrupters; ++i) {
        UINT32& control = m_interrupters[i].control;
        if ((control & (kEventWaits | kEnabled)) != (kEventWaits | kEnabled)) continue;
        control &= ~kEventWaits;
        Interrupt(i);
    }
}

// ---- The worker ----

void Controller::Work() {
    for (const HANDLE events[]{m_end.get(), m_wraps.get(), m_rung.get()};;) {
        const DWORD event = WaitForMultipleObjects(static_cast<DWORD>(std::size(events)), events, FALSE, INFINITE);
        if (event == WAIT_OBJECT_0 || event == WAIT_FAILED) return;
        const std::scoped_lock guard(m_work);
        if (event == WAIT_OBJECT_0 + 1) {
            if (running()) Post({0, static_cast<UINT32>(Code::Good) << 24, kWrapEvent << 10});
            continue;
        }
        for (bool again = true; again;) {
            again = Settle();
            if (!running()) break;
            if (m_bells[0].exchange(0)) {
                m_obeying = again = true;
                Obey();
            }
            for (UINT32 slot = 1; slot <= kSlots; ++slot) {
                const UINT32 bells = m_bells[slot].exchange(0);
                again = again || bells;
                for (UINT32 index = 1; index < kEndpoints; ++index)
                    if (bells >> index & 1) {
                        Endpoint& endpoint = m_slots[slot].endpoints[index];
                        if (endpoint.state == State::Stopped) {
                            endpoint.state = State::Running;
                            Show(m_slots[slot], index);
                        }
                        Serve(slot, index);
                    }
            }
        }
    }
}

std::optional<Controller::Block> Controller::Next(Ring& ring) const {
    Ring next = ring;
    for (int links = 0; links < 8; ++links) {
        Block block;
        // Its last word first: once the cycle bit is right, the others are there.
        if (!memory().Read(next.at + offsetof(Block, control), &block.control, sizeof block.control) || ((block.control & kCycle) != 0) != next.cycle)
            return std::nullopt;
        if (!memory().Read(next.at, &block, sizeof block)) return std::nullopt;
        if (block.type() != kLink) {
            next.at += kSize;
            ring = next;
            return block;
        }
        if (block.control & kToggle) next.cycle = !next.cycle;
        next.at = block.parameter & ~0xFull;
    }
    return std::nullopt;
}

// ---- Commands ----

void Controller::Obey() {
    while (m_obeying) {
        const auto command = Next(m_commands);
        if (!command) return;
        UINT32 slot = command->control >> 24;
        const Code code = Obey(*command, slot);
        Post({m_commands.at - kSize, static_cast<UINT32>(code) << 24, kCommandEvent << 10 | slot << 24});
    }
}

Controller::Code Controller::Obey(const Block& command, UINT32& number) {
    const UINT32 type = command.type(), index = command.control >> 16 & 31;
    if (type == kNoCommand) return Code::Good;
    if (type == kEnableSlot) {
        for (number = 1; number <= std::min(kSlots, m_config); ++number) {
            if (m_slots[number].enabled) continue;
            m_slots[number].enabled = true;
            return Code::Good;
        }
        number = 0;
        return Code::NoSlots;
    }
    if (number == 0 || number > kSlots || !m_slots[number].enabled) return Code::SlotOff;
    Slot& slot = m_slots[number];
    if (type == kDisableSlot) {
        Forget(slot);
        return Code::Good;
    }
    if (type == kAddressDevice) return Address(number, command);
    if (!slot.context) return Code::BadState;
    switch (type) {
    case kConfigureEndpoint: return Configure(slot, command);
    case kEvaluateContext: return Evaluate(slot, command);
    case kResetDevice: return ResetDevice(slot);
    case kResetEndpoint: case kStopEndpoint: case kSetDequeue: break;
    default: return Code::BadBlock;
    }
    if (index == 0 || slot.endpoints[index].state == State::Off) return Code::EndpointOff;
    if (type == kStopEndpoint) return Stop(number, index);
    if (type == kSetDequeue) return Move(slot, index, command);
    if (slot.endpoints[index].state != State::Halted) return Code::BadState;
    slot.endpoints[index].state = State::Stopped;
    Show(slot, index);
    return Code::Good;
}

// The input of a command: which contexts to drop and to add, then the contexts themselves.
Controller::Code Controller::Address(UINT32 number, const Block& command) {
    Slot& slot = m_slots[number];
    const UINT64 input = command.parameter & ~0xFull;
    Context what, device, control;
    if (!memory().Read(input, &what, sizeof what) || !memory().Read(input + kContextSize, &device, sizeof device) ||
        !memory().Read(input + 2 * kContextSize, &control, sizeof control))
        return Code::BadParameter;
    const UINT32 port = device.word[1] >> 16 & 0xFF;
    if (what.word[0] != 0 || what.word[1] != 3 || port == 0 || port > kPorts || device.word[0] & 0xF'FFFF) return Code::BadParameter;
    if (!m_ports[port - 1].device) return Code::Broken;
    UINT64 context = 0;
    if (!memory().Read(m_contexts + 8ull * number, &context, sizeof context) || !(context &= ~0x3Full)) return Code::BadParameter;

    for (UINT32 index = 1; index < kEndpoints; ++index) Close(slot, index);
    slot.context = context;
    slot.port = port;
    device.word[3] = command.control & kOnlyContext ? kDefault << kSlotStateShift : kAddressed << kSlotStateShift | number;
    Open(slot.endpoints[1], 1, control);
    if (!memory().Write(context, &device, sizeof device) || !memory().Write(context + kContextSize, &control, sizeof control)) return Code::BadParameter;
    Show(slot, 1);
    return Code::Good;
}

Controller::Code Controller::Configure(Slot& slot, const Block& command) {
    const UINT64 input = command.parameter & ~0xFull;
    const bool nothing = command.control & kOnlyContext;  // the device loses its configuration
    Context what, wanted, device;
    if (nothing) what.word[0] = ~3u;
    else if (!memory().Read(input, &what, sizeof what) || !memory().Read(input + kContextSize, &wanted, sizeof wanted)) return Code::BadParameter;
    if (what.word[0] & 3 || what.word[1] & 2 || !memory().Read(slot.context, &device, sizeof device)) return Code::BadParameter;
    if (device.word[3] >> kSlotStateShift < kAddressed) return Code::BadState;

    for (UINT32 index = 2; index < kEndpoints; ++index) {
        const bool added = what.word[1] >> index & 1;
        if (!added && !(what.word[0] >> index & 1)) continue;
        Close(slot, index);
        Context endpoint;
        const UINT64 at = static_cast<UINT64>(index) * kContextSize;
        if (added && !memory().Read(input + kContextSize + at, &endpoint, sizeof endpoint)) return Code::BadParameter;
        if (added) Open(slot.endpoints[index], index, endpoint);
        if (!memory().Write(slot.context + at, &endpoint, sizeof endpoint)) return Code::BadParameter;
        Show(slot, index);
    }
    const UINT32 last = nothing ? 1u << 27 : wanted.word[0] & 0xF800'0000;  // the highest endpoint that is there
    device.word[0] = (device.word[0] & 0x07FF'FFFF) | last;
    device.word[3] = (device.word[3] & 0xFF) | (last > 1u << 27 ? kConfigured : kAddressed) << kSlotStateShift;
    return memory().Write(slot.context, &device, sizeof device) ? Code::Good : Code::BadParameter;
}

Controller::Code Controller::Evaluate(const Slot& slot, const Block& command) {
    const UINT64 input = command.parameter & ~0xFull;
    Context what, wanted, now;
    if (!memory().Read(input, &what, sizeof what)) return Code::BadParameter;
    if (what.word[1] & 1) {  // how long the device may take to wake up; where its events go
        if (!memory().Read(input + kContextSize, &wanted, sizeof wanted) || !memory().Read(slot.context, &now, sizeof now)) return Code::BadParameter;
        now.word[1] = (now.word[1] & 0xFFFF'0000) | (wanted.word[1] & 0xFFFF);
        now.word[2] = (now.word[2] & 0x003F'FFFF) | (wanted.word[2] & 0xFFC0'0000);
        if (!memory().Write(slot.context, &now, sizeof now)) return Code::BadParameter;
    }
    if (what.word[1] & 2) {  // the packet size of the control endpoint, known only once the device was asked
        if (!memory().Read(input + 2 * kContextSize, &wanted, sizeof wanted) || !memory().Read(slot.context + kContextSize, &now, sizeof now))
            return Code::BadParameter;
        now.word[1] = (now.word[1] & 0xFFFF) | (wanted.word[1] & 0xFFFF'0000);
        if (!memory().Write(slot.context + kContextSize, &now, sizeof now)) return Code::BadParameter;
    }
    return Code::Good;
}

Controller::Code Controller::ResetDevice(Slot& slot) {
    Context device;
    if (!memory().Read(slot.context, &device, sizeof device)) return Code::BadParameter;
    for (UINT32 index = 2; index < kEndpoints; ++index) {
        if (slot.endpoints[index].state == State::Off) continue;
        Close(slot, index);
        Show(slot, index);
    }
    Abandon(slot, 1);
    device.word[0] = (device.word[0] & 0x07FF'FFFF) | 1u << 27;
    device.word[3] = kDefault << kSlotStateShift;
    return memory().Write(slot.context, &device, sizeof device) ? Code::Good : Code::BadParameter;
}

Controller::Code Controller::Stop(UINT32 number, UINT32 index) {
    Slot& slot = m_slots[number];
    Endpoint& endpoint = slot.endpoints[index];
    Settle();  // what is done is done
    if (endpoint.state != State::Running) return Code::BadState;
    if (!endpoint.jobs.empty()) {
        const Job first = std::move(endpoint.jobs.front());
        Abandon(slot, index);
        Tell(number, index, first, Code::Stopped);
        endpoint.ring = first.from;
    }
    endpoint.state = State::Stopped;
    Show(slot, index);
    return Code::Good;
}

Controller::Code Controller::Move(Slot& slot, UINT32 index, const Block& command) {
    Endpoint& endpoint = slot.endpoints[index];
    if (endpoint.state != State::Stopped) return Code::BadState;
    if (command.status >> 16) return Code::BadBlock;  // of a stream
    endpoint.ring = {command.parameter & ~0xFull, (command.parameter & 1) != 0};
    Show(slot, index);
    return Code::Good;
}

// ---- Slots and endpoints ----

Peripheral* Controller::DeviceOf(const Slot& slot) const noexcept { return slot.port ? m_ports[slot.port - 1].device.get() : nullptr; }

void Controller::Open(Endpoint& endpoint, UINT32 index, const Context& context) {
    const UINT32 type = context.word[1] >> 3 & 7;
    endpoint.state = State::Running;
    endpoint.steady = type == 1 || type == 5;
    endpoint.address = index == 1 ? BYTE{0} : static_cast<BYTE>(index / 2 | (index & 1) << 7);
    endpoint.ring = {static_cast<UINT64>(context.word[3]) << 32 | (context.word[2] & ~0xFu), (context.word[2] & 1) != 0};
}

void Controller::Close(Slot& slot, UINT32 index) {
    Abandon(slot, index);
    slot.endpoints[index] = {};
}

void Controller::Forget(Slot& slot) {
    for (UINT32 index = 1; index < kEndpoints; ++index) Close(slot, index);
    slot = {};
}

void Controller::Abandon(Slot& slot, UINT32 index) {
    Endpoint& endpoint = slot.endpoints[index];
    if (endpoint.jobs.empty()) return;
    if (Peripheral* const device = DeviceOf(slot)) device->Abort(endpoint.address);
    endpoint.jobs.clear();
}

// Writes the state of an endpoint and the place of its ring where the guest reads them.
void Controller::Show(const Slot& slot, UINT32 index) {
    const Endpoint& endpoint = slot.endpoints[index];
    const UINT64 at = slot.context + static_cast<UINT64>(index) * kContextSize;
    UINT32 state = 0;
    if (!slot.context || !memory().Read(at, &state, sizeof state)) return;
    state = (state & ~7u) | static_cast<UINT32>(endpoint.state);
    const UINT64 ring = endpoint.ring.at | (endpoint.ring.cycle ? 1 : 0);
    if (memory().Write(at, &state, sizeof state)) memory().Write(at + 8, &ring, sizeof ring);
}

// ---- Transfers ----

// The next transfer of a ring, once all of it is there: the blocks that are chained; of the control
// endpoint everything from the setup to the status.
std::optional<Controller::Job> Controller::Take(UINT32 slot, UINT32 index) {
    Endpoint& endpoint = m_slots[slot].endpoints[index];
    Ring ring = endpoint.ring;
    Job job{.from = ring, .steps = {}, .transfer = nullptr, .end = std::nullopt};
    for (bool open = false; job.steps.size() < kMostSteps;) {
        const auto block = Next(ring);
        if (!block) return std::nullopt;
        job.steps.push_back({ring.at - kSize, *block});
        if (block->type() == kSetupStage) open = true;
        else if (block->type() == kStatusStage) open = false;
        if (!open && !(block->control & kChain)) break;
    }
    endpoint.ring = ring;

    const auto transfer = std::make_shared<Transfer>(memory(), m_ended, ++m_number, static_cast<BYTE>(slot), static_cast<BYTE>(index));
    transfer->endpoint = endpoint.address;
    for (const Step& step : job.steps) {
        const UINT32 type = step.block.type(), bytes = step.block.status & kBytes;
        if (type == kSetupStage) std::memcpy(&transfer->setup, &step.block.parameter, sizeof transfer->setup);
        if (type != kNormal && type != kDataStage && type != kIsochronous) continue;
        if (bytes) transfer->pieces.push_back({step.block.control & kImmediate ? step.at : step.block.parameter, bytes});
        transfer->length += bytes;
    }
    job.transfer = transfer;
    return job;
}

void Controller::Serve(UINT32 number, UINT32 index) {
    Slot& slot = m_slots[number];
    Endpoint& endpoint = slot.endpoints[index];
    while (endpoint.state == State::Running && endpoint.jobs.size() < kAtOnce) {
        auto job = Take(number, index);
        if (!job) return;
        const auto transfer = job->transfer;
        const bool empty = std::ranges::all_of(
            job->steps, [](const Step& step) { return step.block.type() == kNoOperation || step.block.type() == kEventData; });
        endpoint.jobs.push_back(std::move(*job));
        if (empty) transfer->Finish(End::Good, 0);
        else if (Peripheral* const device = DeviceOf(slot)) device->Start(transfer);
        else transfer->Finish(End::Broken, 0);
    }
}

// Tells the guest of the transfers that have ended, in the order it gave them. False when there were none.
bool Controller::Settle() {
    std::vector<Ended::One> all;
    {
        const std::scoped_lock guard(m_ended->lock);
        all.swap(m_ended->all);
    }
    for (const Ended::One& one : all) {
        Slot& slot = m_slots[one.slot];
        Endpoint& endpoint = slot.endpoints[one.endpoint];
        const auto place = std::ranges::find_if(endpoint.jobs, [&](const Job& job) { return job.transfer->number() == one.number; });
        if (place == endpoint.jobs.end()) continue;  // given up meanwhile
        place->end = one.end;
        place->bytes = std::min(one.bytes, place->transfer->length);
        while (!endpoint.jobs.empty() && endpoint.jobs.front().end) {
            const Job job = std::move(endpoint.jobs.front());
            endpoint.jobs.pop_front();
            Tell(one.slot, one.endpoint, job, static_cast<Code>(*job.end));
            if (*job.end == End::Good || endpoint.steady) continue;
            Abandon(slot, one.endpoint);
            endpoint.ring = job.from;
            endpoint.state = State::Halted;
            Show(slot, one.endpoint);
        }
        Serve(one.slot, one.endpoint);  // there may be more than it takes at once
    }
    return !all.empty();
}

// The events of a transfer: at each block that asks for one, at the block where the data ended early if
// it asks for that, and where it failed. Data that ended early may so have two events: macOS waits for the
// one of the last block too.
void Controller::Tell(UINT32 slot, UINT32 index, const Job& job, Code code) {
    UINT32 left = job.bytes, total = 0;
    bool told = false, shortened = false;
    for (const auto& [at, block] : job.steps) {
        const UINT32 type = block.type(), size = block.status & kBytes;
        UINT32 moved = 0;
        if (type == kSetupStage) {
            moved = size;
        } else if (type == kStatusStage) {
            told = shortened = false;
        } else if (type == kNormal || type == kDataStage || type == kIsochronous) {
            moved = std::min(size, left);
            shortened = shortened || (moved < size && code == Code::Good);
            left -= moved;
            total += moved;
        }
        if (block.control & kTell || (!told && ((shortened && block.control & kOnShort) || (code != Code::Good && left == 0)))) {
            const UINT32 result = static_cast<UINT32>(shortened ? Code::Short : code) << 24, from = kTransferEvent << 10 | index << 16 | slot << 24,
                         target = block.status >> 22;
            if (type == kEventData) Post({block.parameter, result | (std::exchange(total, 0) & 0xFF'FFFF), from | kIsEventData}, target);
            else Post({at, result | (size - moved), from}, target);
            if (code != Code::Good) return;
            told = true;
        }
        if (type == kSetupStage) told = false;
    }
}

}  // namespace WM::Usb
