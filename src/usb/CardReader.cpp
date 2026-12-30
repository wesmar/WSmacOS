// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "usb/CardReader.h"
#include <algorithm>
#include <cstring>

namespace WM::Usb {
namespace {

constexpr BYTE kCommands = 0x01, kAnswers = 0x82, kNews = 0x83;  // the endpoints
constexpr UINT32 kMostData = 65544, kMostMessage = kMostData + 10;

enum Type : BYTE {
    kSetParameters = 0x61, kPowerOn, kPowerOff, kSlotStatus = 0x65, kTransfer = 0x6F, kGetParameters = 0x6C, kResetParameters, kClock, kAbort = 0x72,
    kNewsOfSlot = 0x50, kData = 0x80, kStatus, kParameters
};
// The state of the card; whether the command failed, or needs more time; why it failed.
constexpr BYTE kActive = 0, kInactive = 1, kAbsent = 2, kFailed = 0x40, kLater = 0x80, kMute = 0xFE, kUnknown = 0;

constexpr DWORD kPatienceMs = 1000;  // then the guest is asked for more time

// What the reader does by itself: the power, the speed and the protocol; it takes whole commands, long ones too.
constexpr UINT32 kFeatures = 0x0004'04BE;

// Calls something every second, for as long as it lives.
class Reminder {
public:
    explicit Reminder(std::function<void()> remind)
        : m_remind(std::move(remind)),
          m_timer(CreateThreadpoolTimer([](PTP_CALLBACK_INSTANCE, PVOID self, PTP_TIMER) { static_cast<Reminder*>(self)->m_remind(); }, this, nullptr)) {
        if (!m_timer) return;
        ULARGE_INTEGER due{};
        due.QuadPart = static_cast<ULONGLONG>(-10'000ll * kPatienceMs);
        FILETIME first{due.LowPart, due.HighPart};
        SetThreadpoolTimer(m_timer, &first, kPatienceMs, 0);
    }
    ~Reminder() {
        if (!m_timer) return;
        SetThreadpoolTimer(m_timer, nullptr, 0, 0);
        WaitForThreadpoolTimerCallbacks(m_timer, TRUE);
        CloseThreadpoolTimer(m_timer);
    }
    Reminder(const Reminder&) = delete;
    Reminder& operator=(const Reminder&) = delete;

private:
    const std::function<void()> m_remind;
    const PTP_TIMER m_timer;
};

}  // namespace

CardReader::CardReader(std::unique_ptr<CardSlot> slot) : m_slot(std::move(slot)) {
    std::vector<BYTE> all;
    Append(all, {9, 4, 0, 0, 3, 0x0B, 0, 0, 0});  // smart cards
    Append(all, {54, 0x21, 0x10, 0x01, 0, 7});    // one slot, any voltage
    AppendNumber(all, UINT32{3});                 // T=0 and T=1
    for (const UINT32 clock : {4000u, 4000u}) AppendNumber(all, clock);
    Append(all, {0});
    for (const UINT32 rate : {10753u, 344105u}) AppendNumber(all, rate);
    Append(all, {0});
    for (const UINT32 number : {254u, 0u, 0u, kFeatures, kMostMessage}) AppendNumber(all, number);
    Append(all, {0xFF, 0xFF, 0, 0, 0, 1});
    AppendPipe(all, kCommands, 2, 1024);
    AppendPipe(all, kAnswers, 2, 1024);
    AppendPipe(all, kNews, 3, 8, 8);
    Describe({.vendor = 0x1209, .product = 0x0002, .kind = {0, 0, 0}, .configuration = std::move(all), .interfaces = 1, .name = m_slot->name()});
    m_worker = std::jthread([this] { Work(); });
    m_slot->Watch([this] { Notify(); });
}

CardReader::~CardReader() {
    m_slot->Watch(nullptr);
    SetEvent(m_end.get());
}

BYTE CardReader::state() const noexcept { return !m_slot->present() ? kAbsent : m_powered ? kActive : kInactive; }

bool CardReader::Answer(const Setup& setup, std::vector<BYTE>&) {
    return setup.request == 1;
}  // of its own requests only that to give up a command, which the message below completes

void CardReader::Reset() {
    for (const BYTE pipe : {kCommands, kAnswers, kNews}) Abort(pipe);
    {
        const std::scoped_lock guard(m_lock);
        m_heard.clear();
        m_commands.clear();
        m_answers.clear();
        m_sent = 0;
        m_told.reset();
    }
    Gadget::Reset();
}

void CardReader::Abort(BYTE endpoint) {
    const std::scoped_lock guard(m_lock);
    if (endpoint == kAnswers) m_waiting.clear();
    if (endpoint == kNews) m_listening.clear();
}

void CardReader::Move(std::shared_ptr<const Transfer> transfer) {
    if (transfer->endpoint == kCommands) {
        std::vector<BYTE> part(std::min(transfer->length, kMostMessage));
        if (!part.empty() && !transfer->Read(0, part.data(), static_cast<UINT32>(part.size()))) return transfer->Finish(End::Broken, 0);
        {
            const std::scoped_lock guard(m_lock);
            m_heard.append_range(part);
            for (Message message{}; m_heard.size() >= sizeof message;) {
                std::memcpy(&message, m_heard.data(), sizeof message);
                const std::size_t size = sizeof message + std::min(message.length, kMostData);
                if (m_heard.size() < size) break;
                m_commands.emplace_back(m_heard.begin(), m_heard.begin() + static_cast<std::ptrdiff_t>(size));
                m_heard.erase(m_heard.begin(), m_heard.begin() + static_cast<std::ptrdiff_t>(size));
            }
        }
        SetEvent(m_asked.get());
        return transfer->Finish(End::Good, transfer->length);
    }
    if (transfer->endpoint != kAnswers && transfer->endpoint != kNews) return transfer->Finish(End::Stalled, 0);
    const bool news = transfer->endpoint == kNews;
    {
        const std::scoped_lock guard(m_lock);
        (news ? m_listening : m_waiting).push_back(std::move(transfer));
        if (!news) Send();
    }
    if (news) Notify();
}

void CardReader::Send() {
    while (!m_answers.empty() && !m_waiting.empty()) {
        const auto transfer = std::move(m_waiting.front());
        m_waiting.pop_front();
        const std::vector<BYTE>& answer = m_answers.front();
        const UINT32 part = static_cast<UINT32>(std::min<std::size_t>(transfer->length, answer.size() - m_sent));
        const bool written = transfer->Write(0, answer.data() + m_sent, part);
        transfer->Finish(written ? End::Good : End::Broken, written ? part : 0);
        if ((m_sent += part) < answer.size()) continue;
        m_answers.pop_front();
        m_sent = 0;
    }
}

void CardReader::Say(std::vector<BYTE> answer) {
    const std::scoped_lock guard(m_lock);
    m_answers.push_back(std::move(answer));
    Send();
}

void CardReader::Notify() {
    const bool present = m_slot->present();
    if (!present) m_powered = false;
    const std::scoped_lock guard(m_lock);
    if (m_told == present || m_listening.empty()) return;
    const std::array<BYTE, 2> news{kNewsOfSlot, static_cast<BYTE>(present ? 3 : 2)};
    const auto transfer = std::move(m_listening.front());
    m_listening.pop_front();
    const UINT32 size = std::min(transfer->length, static_cast<UINT32>(news.size()));
    transfer->Finish(transfer->Write(0, news.data(), size) ? End::Good : End::Broken, size);
    m_told = present;
}

void CardReader::Work() {
    const HANDLE waits[]{m_end.get(), m_asked.get()};
    while (WaitForMultipleObjects(static_cast<DWORD>(std::size(waits)), waits, FALSE, INFINITE) == WAIT_OBJECT_0 + 1)
        for (;;) {
            std::vector<BYTE> command;
            {
                const std::scoped_lock guard(m_lock);
                if (m_commands.empty()) break;
                command = std::move(m_commands.front());
                m_commands.pop_front();
            }
            Message message{};
            std::memcpy(&message, command.data(), sizeof message);
            const Reminder reminder([&] { Say({kData, 0, 0, 0, 0, message.slot, message.number, static_cast<BYTE>(state() | kLater), 1, 0}); });
            Say(Obey(message, std::span(command).subspan(sizeof message)));
        }
}

std::vector<BYTE> CardReader::Obey(const Message& message, std::span<const BYTE> data) {
    const auto answer = [&](BYTE type, BYTE failed, BYTE error, BYTE last, std::span<const BYTE> content = {}) {
        std::vector<BYTE> all{type};
        AppendNumber(all, static_cast<UINT32>(content.size()));
        Append(all, {message.slot, message.number, state() | failed, error, last});
        all.append_range(content);
        return all;
    };
    const auto parameters = [&] {
        constexpr std::array<BYTE, 5> kZero{0x11, 0x00, 0x00, 0x0A, 0x00};
        constexpr std::array<BYTE, 7> kOne{0x11, 0x10, 0x00, 0x4D, 0x00, 0xFE, 0x00};
        const bool first = m_slot->first();
        return answer(kParameters, 0, 0, first, first ? std::span<const BYTE>(kOne) : std::span<const BYTE>(kZero));
    };
    if (message.slot != 0) return answer(kStatus, kFailed, 5, 0);  // the byte of the message that is wrong
    switch (message.type) {
    case kPowerOn: {
        const std::vector<BYTE> hello = m_slot->PowerOn();
        m_powered = !hello.empty();
        return m_powered ? answer(kData, 0, 0, 0, hello) : answer(kData, kFailed, kMute, 0);
    }
    case kPowerOff:
        m_slot->PowerOff();
        m_powered = false;
        return answer(kStatus, 0, 0, 1);
    case kSlotStatus: case kClock: case kAbort: return answer(kStatus, 0, 0, 0);
    case kGetParameters: case kResetParameters: case kSetParameters: return m_powered ? parameters() : answer(kParameters, kFailed, kMute, 0);
    case kTransfer: {
        const auto said = m_powered ? m_slot->Transmit(data) : std::nullopt;
        return said ? answer(kData, 0, 0, 0, *said) : answer(kData, kFailed, kMute, 0);
    }
    default: return answer(kStatus, kFailed, kUnknown, 0);
    }
}

}  // namespace WM::Usb
