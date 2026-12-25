// WSmacOS © 2026 Marek Wesołowski - wesmar
// Lends macOS the USB devices that the user chose, whenever they are plugged in, and gives them back to Windows.
#pragma once
#include "support/Common.h"
#include "support/Handle.h"
#include "usb/Inventory.h"
#include "usb/Peripheral.h"
#include <Windows.h>
#include <cfgmgr32.h>
#include <functional>
#include <map>
#include <set>
#include <thread>

namespace WM::Usb {

class Lender {
public:
    using PlugFn = std::function<bool(const std::shared_ptr<Peripheral>&)>;  // false: there is no room
    using UnplugFn = std::function<void(const std::shared_ptr<Peripheral>&)>;

    // `wanted`: Found::id of each. All functions are called by a thread of this object.
    Lender(std::vector<std::wstring> wanted, PlugFn plug, UnplugFn unplug, LogFn say);
    ~Lender();  // Windows has them all back
    Lender(const Lender&) = delete;
    Lender& operator=(const Lender&) = delete;

    void Change(std::vector<std::wstring> wanted);

private:
    void Work();
    void Look(const std::vector<std::wstring>& wanted);
    void Lend(const Found& found);
    void Refuse(const Found& found, const std::wstring& reason);

    const PlugFn m_plug;
    const UnplugFn m_unplug;
    const LogFn m_say;
    const KernelHandle m_end{CreateEventW(nullptr, TRUE, FALSE, nullptr)}, m_changed{CreateEventW(nullptr, FALSE, FALSE, nullptr)};
    HCMNOTIFICATION m_news = nullptr;
    std::mutex m_lock;
    std::vector<std::wstring> m_wanted;  // under the lock; the rest belongs to the worker
    std::map<std::wstring, std::shared_ptr<Peripheral>> m_lent;
    std::set<std::wstring> m_refused;  // not tried again until it was pulled out or chosen anew
    std::jthread m_worker;
};

}  // namespace WM::Usb
