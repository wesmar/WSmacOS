// WSmacOS © 2026 Marek Wesołowski - wesmar
// The smart card readers of Windows (PC/SC), each as a USB reader for macOS, for as long as Windows has them.
#pragma once
#include "support/Common.h"
#include "support/Handle.h"
#include "usb/CardReader.h"
#include <map>
#include <thread>

namespace WM::Usb {

class SmartCards {
public:
    using ReaderFn = std::function<void(const std::shared_ptr<CardReader>&)>;

    // Both are called by a thread of this object.
    SmartCards(ReaderFn come, ReaderFn gone);
    ~SmartCards();
    SmartCards(const SmartCards&) = delete;
    SmartCards& operator=(const SmartCards&) = delete;

private:
    class Slot;
    struct Known {
        Slot* slot;  // of the reader
        std::shared_ptr<CardReader> reader;
        DWORD state;
    };

    void Work();
    void Look(UINT_PTR context);
    [[nodiscard]] bool Wait(UINT_PTR context);

    const ReaderFn m_come, m_gone;
    const KernelHandle m_end{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    std::map<std::wstring, Known> m_readers;
    std::mutex m_lock;
    UINT_PTR m_context = 0;  // of the wait that the end breaks off
    std::jthread m_worker;
};

}  // namespace WM::Usb
