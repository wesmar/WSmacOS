// WSmacOS © 2026 Marek Wesołowski - wesmar
// A reader of Windows for smart cards, contact or contactless (NFC), as a USB reader (CCID 1.1). macOS
// has the driver. Whole commands (APDUs) pass; how they travel to the card is up to the reader.
#pragma once
#include "support/Handle.h"
#include "usb/Gadget.h"
#include <deque>
#include <functional>
#include <optional>
#include <span>
#include <thread>

namespace WM::Usb {

// The place for one card.
class CardSlot {
public:
    using ChangedFn = std::function<void()>;

    virtual ~CardSlot() = default;
    [[nodiscard]] virtual const std::wstring& name() const noexcept = 0;
    [[nodiscard]] virtual bool present() const noexcept = 0;
    virtual void Watch(ChangedFn changed) = 0;  // whenever a card comes or goes; nullptr: no more, once this has returned
    // By one thread, and they may take as long as the card does.
    virtual std::vector<BYTE> PowerOn() = 0;  // its answer to reset; empty: it does not answer
    virtual void PowerOff() = 0;
    [[nodiscard]] virtual bool first() const noexcept = 0;  // whether it speaks T=1; else T=0
    virtual std::optional<std::vector<BYTE>> Transmit(std::span<const BYTE> command) = 0;
};

class CardReader final : public Gadget {
public:
    explicit CardReader(std::unique_ptr<CardSlot> slot);
    ~CardReader() override;

    void Abort(BYTE endpoint) override;
    void Reset() override;

private:
#pragma pack(push, 1)
    struct Message {  // the first bytes of all that is said
        BYTE type;
        UINT32 length;
        BYTE slot, number;
        std::array<BYTE, 3> rest;
    };
#pragma pack(pop)
    static_assert(sizeof(Message) == 10);

    bool Answer(const Setup& setup, std::vector<BYTE>& data) override;
    void Move(std::shared_ptr<const Transfer> transfer) override;
    void Work();
    std::vector<BYTE> Obey(const Message& message, std::span<const BYTE> data);
    [[nodiscard]] BYTE state() const noexcept;
    void Say(std::vector<BYTE> answer);
    void Notify();
    void Send();  // with m_lock held

    const std::unique_ptr<CardSlot> m_slot;
    const KernelHandle m_end{CreateEventW(nullptr, TRUE, FALSE, nullptr)}, m_asked{CreateEventW(nullptr, FALSE, FALSE, nullptr)};
    std::atomic<bool> m_powered = false;

    std::mutex m_lock;  // everything below
    std::vector<BYTE> m_heard;  // of a command, until it is complete
    std::deque<std::vector<BYTE>> m_commands, m_answers;
    std::size_t m_sent = 0;  // of the first answer
    std::deque<std::shared_ptr<const Transfer>> m_waiting, m_listening;  // for answers; for news of the card
    std::optional<bool> m_told;  // the last news: whether there is a card
    std::jthread m_worker;       // last: it ends before the rest goes
};

}  // namespace WM::Usb
