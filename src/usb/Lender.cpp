// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "usb/Lender.h"
#include "support/Text.h"
#include "usb/Borrowed.h"
#include "usb/Ports.h"
#include <algorithm>
#include <iterator>

namespace WM::Usb {
namespace {

std::shared_ptr<Peripheral> Open(const Found& found) {
    const Maker maker{found.vendor, found.product, found.name};
    switch (found.kind) {
    case Found::Kind::Key: return SecurityKey::Open(found.path, maker);
    case Found::Kind::Serial: return SerialPort::Open(found.path, maker);
    default: return Borrowed::Open(found.path);
    }
}

}  // namespace

Lender::Lender(std::vector<std::wstring> wanted, PlugFn plug, UnplugFn unplug, LogFn say)
    : m_plug(std::move(plug)), m_unplug(std::move(unplug)), m_say(std::move(say)), m_wanted(std::move(wanted)) {
    CM_NOTIFY_FILTER filter{.cbSize = sizeof filter, .Flags = CM_NOTIFY_FILTER_FLAG_ALL_INTERFACE_CLASSES, .FilterType = CM_NOTIFY_FILTER_TYPE_DEVICEINTERFACE};
    CM_Register_Notification(&filter, m_changed.get(), [](HCMNOTIFICATION, PVOID changed, CM_NOTIFY_ACTION, PCM_NOTIFY_EVENT_DATA, DWORD) -> DWORD {
        SetEvent(changed);
        return ERROR_SUCCESS;
    }, &m_news);
    m_worker = std::jthread([this] { Work(); });
}

Lender::~Lender() {
    if (m_news) CM_Unregister_Notification(m_news);
    SetEvent(m_end.get());
}

void Lender::Change(std::vector<std::wstring> wanted) {
    {
        const std::scoped_lock guard(m_lock);
        m_wanted = std::move(wanted);
    }
    SetEvent(m_changed.get());
}

void Lender::Work() {
    const HANDLE waits[]{m_end.get(), m_changed.get()};
    do {
        std::vector<std::wstring> wanted;
        {
            const std::scoped_lock guard(m_lock);
            wanted = m_wanted;
        }
        Look(wanted);
    } while (WaitForMultipleObjects(static_cast<DWORD>(std::size(waits)), waits, FALSE, INFINITE) == WAIT_OBJECT_0 + 1);
    Look({});
}

void Lender::Look(const std::vector<std::wstring>& wanted) {
    const std::vector<Found> present = Inventory(true);
    const auto there = [&](const std::wstring& id) { return std::ranges::contains(wanted, id) && std::ranges::contains(present, id, &Found::id); };
    std::erase_if(m_refused, [&](const std::wstring& id) { return !there(id); });
    std::erase_if(m_lent, [&](const auto& lent) {
        if (there(lent.first)) return false;
        m_unplug(lent.second);
        return true;
    });
    ReturnOthers(wanted);
    for (const Found& found : present)
        if (there(found.id) && !m_lent.contains(found.id) && !m_refused.contains(found.id)) Lend(found);
}

void Lender::Lend(const Found& found) {
    if (found.kind == Found::Kind::Whole && found.path.empty()) {
        if (const auto taken = Take(found.id); !taken) return Refuse(found, taken.error());
        SetEvent(m_changed.get());  // it is another device to Windows now: look again
        return;
    }
    auto device = Open(found);
    if (!device) return Refuse(found, ErrorText(Text::Get(IDS_ERR_USB_IN_USE), GetLastError()));
    if (!m_plug(device)) return Refuse(found, Text::Get(IDS_ERR_USB_FULL));
    m_lent.emplace(found.id, std::move(device));
    m_say(Text::Format(IDS_LOG_USB_LENT, found.name));
}

void Lender::Refuse(const Found& found, const std::wstring& reason) {
    m_refused.insert(found.id);
    m_say(Text::Format(IDS_LOG_USB_REFUSED, found.name, reason));
}

}  // namespace WM::Usb
