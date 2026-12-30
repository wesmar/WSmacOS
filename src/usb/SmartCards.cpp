// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "usb/SmartCards.h"
#include <winscard.h>
#include <algorithm>
#include <array>
#pragma comment(lib, "winscard.lib")

namespace WM::Usb {
namespace {

constexpr wchar_t kPlugged[] = L"\\\\?PnP?\\Notification";  // stands for "a reader came or went"
constexpr DWORD kBothProtocols = SCARD_PROTOCOL_T0 | SCARD_PROTOCOL_T1;
constexpr DWORD kMostAnswer = 65538;

// Readers that are none: the SIM card of the computer, and the keys of Windows Hello.
constexpr std::array kOthers{L"Microsoft UICC", L"Windows Hello", L"Microsoft Virtual"};

struct Context {
    SCARDCONTEXT value = 0;
    LONG error;
    Context() : error(SCardEstablishContext(SCARD_SCOPE_USER, nullptr, nullptr, &value)) {}
    ~Context() { if (value) SCardReleaseContext(value); }
    Context(const Context&) = delete;
    Context& operator=(const Context&) = delete;
};

std::vector<std::wstring> Readers(SCARDCONTEXT context) {
    std::vector<std::wstring> names;
    LPWSTR all = nullptr;
    DWORD size = SCARD_AUTOALLOCATE;
    if (SCardListReadersW(context, nullptr, reinterpret_cast<LPWSTR>(&all), &size) != SCARD_S_SUCCESS) return names;
    for (const wchar_t* name = all; *name; name += names.back().size() + 1) names.emplace_back(name);
    SCardFreeMemory(context, all);
    std::erase_if(names, [](const std::wstring& name) { return std::ranges::any_of(kOthers, [&](const wchar_t* other) { return name.starts_with(other); }); });
    return names;
}

UINT16 StatusOf(const std::vector<BYTE>& answer) { return answer.size() < 2 ? UINT16{0} : static_cast<UINT16>(answer[answer.size() - 2] << 8 | answer.back()); }

}  // namespace

class SmartCards::Slot final : public CardSlot {
public:
    explicit Slot(std::wstring name) : m_name(std::move(name)) {}
    ~Slot() override { Slot::PowerOff(); }

    // By the thread that watches the readers.
    void Set(bool present) {
        if (m_present.exchange(present) == present) return;
        const std::scoped_lock guard(m_lock);
        if (m_changed) m_changed();
    }

    [[nodiscard]] const std::wstring& name() const noexcept override { return m_name; }
    [[nodiscard]] bool present() const noexcept override { return m_present; }
    [[nodiscard]] bool first() const noexcept override { return m_protocol == SCARD_PROTOCOL_T1; }
    void Watch(ChangedFn changed) override {
        const std::scoped_lock guard(m_lock);
        m_changed = std::move(changed);
    }

    std::vector<BYTE> PowerOn() override {
        if (m_card && SCardReconnect(m_card, SCARD_SHARE_SHARED, kBothProtocols, SCARD_RESET_CARD, &m_protocol) != SCARD_S_SUCCESS) PowerOff();
        if (!m_card && SCardConnectW(m_context.value, m_name.c_str(), SCARD_SHARE_SHARED, kBothProtocols, &m_card, &m_protocol) != SCARD_S_SUCCESS) {
            m_card = 0;
            return std::vector<BYTE>{};
        }
        std::vector<BYTE> hello(33);
        DWORD size = static_cast<DWORD>(hello.size());
        if (SCardGetAttrib(m_card, SCARD_ATTR_ATR_STRING, hello.data(), &size) != SCARD_S_SUCCESS) size = 0;
        hello.resize(size);
        return hello;
    }
    void PowerOff() override {
        if (m_card) SCardDisconnect(std::exchange(m_card, 0), SCARD_LEAVE_CARD);  // a program of Windows may be using it too
    }
    std::optional<std::vector<BYTE>> Transmit(std::span<const BYTE> command) override {
        return m_protocol == SCARD_PROTOCOL_T0 ? Pieces(command) : Pass(command);
    }

private:
    std::optional<std::vector<BYTE>> Pass(std::span<const BYTE> command) {
        std::vector<BYTE> answer(kMostAnswer);
        DWORD size = static_cast<DWORD>(answer.size());
        const auto* protocol = m_protocol == SCARD_PROTOCOL_T1 ? SCARD_PCI_T1 : SCARD_PCI_T0;
        if (!m_card || SCardTransmit(m_card, protocol, command.data(), static_cast<DWORD>(command.size()), nullptr, answer.data(), &size) != SCARD_S_SUCCESS)
            return std::nullopt;
        answer.resize(size);
        return answer;
    }

    // T=0 knows either data for the card or data from it. A command with both goes in two steps, as every
    // reader for whole commands does it (ISO 7816-3, 12.2).
    std::optional<std::vector<BYTE>> Pieces(std::span<const BYTE> command) {
        std::vector<BYTE> sent(command.begin(), command.end());
        if (sent.size() == 4) sent.push_back(0);
        const std::size_t data = sent.size() > 5 && sent[4] ? sent[4] : 0;
        const bool both = data && sent.size() == 6 + data;
        const BYTE wanted = both ? sent.back() : BYTE{0};
        if (both) sent.pop_back();
        auto answer = Pass(sent);
        if (answer && sent.size() == 5 && StatusOf(*answer) >> 8 == 0x6C) {  // it has another length to give
            sent[4] = answer->back();
            answer = Pass(sent);
        }
        std::vector<BYTE> all;
        while (both && answer && StatusOf(*answer) >> 8 == 0x61 && all.size() < kMostAnswer) {
            const BYTE more = answer->back(), length = all.empty() && wanted && (more == 0 || wanted < more) ? wanted : more;
            answer->resize(answer->size() - 2);
            all.append_range(*answer);
            answer = Pass(std::array<BYTE, 5>{sent[0], 0xC0, 0, 0, length});
        }
        if (answer) answer->insert(answer->begin(), all.begin(), all.end());
        return answer;
    }

    const std::wstring m_name;
    const Context m_context;
    SCARDHANDLE m_card = 0;
    DWORD m_protocol = 0;
    std::atomic<bool> m_present = false;
    std::mutex m_lock;
    ChangedFn m_changed;
};

SmartCards::SmartCards(ReaderFn come, ReaderFn gone) : m_come(std::move(come)), m_gone(std::move(gone)), m_worker([this] { Work(); }) {}

SmartCards::~SmartCards() {
    SetEvent(m_end.get());
    // Cancelling does nothing to a wait that is only about to begin: so it is repeated until the thread is gone.
    do {
        const std::scoped_lock guard(m_lock);
        if (m_context) SCardCancel(m_context);
    } while (WaitForSingleObject(m_worker.native_handle(), 20) == WAIT_TIMEOUT);
}

// Windows runs the service for smart cards only while there is a reader.
void SmartCards::Work() {
    const HANDLE started = SCardAccessStartedEvent();
    const HANDLE waits[]{m_end.get(), started};
    while (started && WaitForMultipleObjects(static_cast<DWORD>(std::size(waits)), waits, FALSE, INFINITE) == WAIT_OBJECT_0 + 1) {
        if (const Context context; context.error == SCARD_S_SUCCESS) {
            const auto cancellable = [&](SCARDCONTEXT value) {
                const std::scoped_lock guard(m_lock);
                m_context = value;
            };
            cancellable(context.value);
            do Look(context.value);
            while (Wait(context.value));
            cancellable(0);
        }
        for (const auto& [name, known] : m_readers) m_gone(known.reader);
        m_readers.clear();
        if (WaitForSingleObject(m_end.get(), 1000) == WAIT_OBJECT_0) break;  // the service is just starting or stopping
    }
    if (started) SCardReleaseStartedEvent();
}

void SmartCards::Look(UINT_PTR context) {
    const std::vector<std::wstring> present = Readers(context);
    std::erase_if(m_readers, [&](const auto& known) {
        const bool gone = !std::ranges::contains(present, known.first);
        if (gone) m_gone(known.second.reader);
        return gone;
    });
    for (const std::wstring& name : present) {
        if (m_readers.contains(name)) continue;
        auto slot = std::make_unique<Slot>(name);
        Slot* const place = slot.get();
        const auto reader = std::make_shared<CardReader>(std::move(slot));
        m_readers.emplace(name, Known{place, reader, SCARD_STATE_UNAWARE});
        m_come(reader);
    }
}

// Until readers come or go. False: it is over, or the service has stopped.
bool SmartCards::Wait(UINT_PTR context) {
    DWORD plugged = SCARD_STATE_UNAWARE;
    for (bool seen = false; WaitForSingleObject(m_end.get(), 0) != WAIT_OBJECT_0;) {
        std::vector<SCARD_READERSTATEW> states;
        for (const auto& [name, known] : m_readers) states.push_back({.szReader = name.c_str(), .dwCurrentState = known.state});
        states.push_back({.szReader = kPlugged, .dwCurrentState = plugged});
        if (SCardGetStatusChangeW(context, INFINITE, states.data(), static_cast<DWORD>(states.size())) != SCARD_S_SUCCESS) return false;
        for (std::size_t i = 0; auto& [name, known] : m_readers) {
            const DWORD state = states[i++].dwEventState;
            known.state = state & ~static_cast<DWORD>(SCARD_STATE_CHANGED);
            known.slot->Set((state & SCARD_STATE_PRESENT) && !(state & SCARD_STATE_MUTE));
            if (state & (SCARD_STATE_UNKNOWN | SCARD_STATE_IGNORE)) return true;
        }
        const DWORD state = states.back().dwEventState;
        if (std::exchange(seen, true) && state & SCARD_STATE_CHANGED) return true;
        plugged = state & ~static_cast<DWORD>(SCARD_STATE_CHANGED);
    }
    return false;
}

}  // namespace WM::Usb
