// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "bridges/Notices.h"
#include "apps/Shortcut.h"
#include "guest/Commands.h"
#include "resources/resource.h"
#include "support/Journal.h"
#include "support/Json.h"
#include "support/Text.h"
#include <Windows.h>
#include <objbase.h>
#include <winrt/Windows.Data.Xml.Dom.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.Notifications.h>
#include <format>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>

namespace WM::Bridges {
namespace {

namespace Toasts = winrt::Windows::UI::Notifications;

constexpr ULONGLONG kSteadyMs = 10'000;  // a helper that lived shorter is not started again before macOS is
constexpr DWORD kFarewellMs = 5000;
constexpr wchar_t kSystem[] = L"com.apple.systempreferences";  // speaks for the parts of macOS that are no applications

std::wstring Escaped(std::wstring_view text) {
    std::wstring safe;
    for (const wchar_t c : text) {
        if (c == L'&') safe += L"&amp;";
        else if (c == L'<') safe += L"&lt;";
        else if (c == L'>') safe += L"&gt;";
        else if (c >= L' ' || c == L'\n' || c == L'\t') safe += c;  // XML has no place for the others
    }
    return safe;
}

// What Windows shows of them, for as long as this lives.
class Shown {
public:
    explicit Shown(const Notices::Mac& mac) : m_mac(mac), m_door(std::make_shared<Door>()) { m_door->open = mac.open; }
    ~Shown() {
        {
            const std::scoped_lock guard(m_door->mutex);
            m_door->open = nullptr;  // a click may come at any time, on a thread of Windows
        }
        while (!m_all.empty()) Remove(m_all.begin()->first);
    }
    Shown(const Shown&) = delete;
    Shown& operator=(const Shown&) = delete;

    void Add(const std::wstring& id, const std::wstring& owner, const Json::Value& said) {
        std::wstring texts;
        for (const wchar_t* part : {L"title", L"subtitle", L"body"})
            if (const std::wstring text = said.StringOr(part); !text.empty()) texts += L"<text>" + Escaped(text) + L"</text>";
        if (texts.empty()) return;
        const std::vector<Apps::App> apps = Apps::Known(m_mac.folder);
        const Apps::App* app = Apps::Find(apps, owner);
        if (!app) app = Apps::Find(apps, kSystem);
        if (!app) return;
        try {
            const std::wstring name = Apps::Introduce(*app);
            winrt::Windows::Data::Xml::Dom::XmlDocument content;
            // Silent: macOS plays the sound itself.
            content.LoadXml(L"<toast><visual><binding template=\"ToastGeneric\">" + texts + L"</binding></visual><audio silent=\"true\"/></toast>");
            Toasts::ToastNotification toast(content);
            toast.Tag(id);
            toast.Activated([door = m_door, app = app->id](auto&&...) {
                const std::scoped_lock guard(door->mutex);
                if (door->open) door->open(app);
            });
            Toasts::ToastNotificationManager::CreateToastNotifier(name).Show(toast);
            m_all.insert_or_assign(id, One{name, toast});
        } catch (const winrt::hresult_error& error) { Fail(error); }
    }

    void Remove(const std::wstring& id) {
        const auto found = m_all.find(id);
        if (found == m_all.end()) return;
        try {
            Toasts::ToastNotificationManager::CreateToastNotifier(found->second.name).Hide(found->second.toast);
        } catch (const winrt::hresult_error& error) { Fail(error); }
        m_all.erase(found);
    }

private:
    struct One {
        std::wstring name;  // as Windows knows the application
        Toasts::ToastNotification toast;
    };
    struct Door {
        std::mutex mutex;
        std::function<void(std::wstring app)> open;
    };

    static void Fail(const winrt::hresult_error& error) { Journal::Write(std::format(L"notices: Windows says 0x{:08X}", static_cast<std::uint32_t>(error.code()))); }

    const Notices::Mac& m_mac;
    std::shared_ptr<Door> m_door;
    std::map<std::wstring, One> m_all;
};

}  // namespace

Result<> Notices::Open() {
    m_end.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!m_end) return Fail(ErrorText(Text::Get(IDS_ERR_DEVICE), GetLastError()));
    m_thread = std::jthread([this] { Work(); });
    return {};
}

Notices::~Notices() {
    if (m_end) SetEvent(m_end.get());  // the thread joins
}

bool Notices::Wait(HANDLE event) const {
    const HANDLE events[]{m_end.get(), event};
    return WaitForMultipleObjects(static_cast<DWORD>(std::size(events)), events, FALSE, INFINITE) == WAIT_OBJECT_0 + 1;
}

void Notices::Work() {
    SetThreadDescription(GetCurrentThread(), L"WSmacOS notifications");
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return;
    while (Wait(m_mac.agent.listening())) {
        const ULONGLONG since = GetTickCount64();
        if (const auto served = Serve(); !served) Journal::Write(L"notices: " + served.error());
        if (GetTickCount64() - since < kSteadyMs && !Wait(m_mac.agent.silent())) break;
    }
    CoUninitialize();
}

Result<> Notices::Serve() {
    const std::string helper = FileBytes(m_mac.helper);
    if (helper.empty()) return Fail(ErrorText(m_mac.helper.wstring(), ERROR_FILE_NOT_FOUND));
    const auto process = Guest::Process::Start(m_mac.agent, m_mac.sockets, {.words = {L"/bin/sh", L"-c", Guest::kUntilDesktop + FromUtf8(EmbeddedText(IDR_NOTICES)), L"notices", std::to_wstring(helper.size())}, .environment = {L"PATH=/usr/bin:/bin:/usr/sbin:/sbin"}, .terminal = {}});
    if (!process) return Fail(process.error());
    process->in().Write(helper);

    Shown shown(m_mac);
    const auto hear = [&](std::string_view line) {
        const auto said = Json::Parse(line);
        if (!said) return;
        if (const std::wstring gone = said->StringOr(L"gone"); !gone.empty()) return shown.Remove(gone);
        const std::wstring id = said->StringOr(L"new"), app = said->StringOr(L"app");
        if (id.empty()) return;
        const bool seen = m_mac.seen();
        Journal::Write(std::format(L"notices: one of {}{}", app, seen ? L", seen on the desktop of macOS" : L""));
        if (!seen) shown.Add(id, app, *said);
    };
    const HANDLE events[]{m_end.get(), process->out().readable()};
    std::string heard;
    while (WaitForMultipleObjects(static_cast<DWORD>(std::size(events)), events, FALSE, INFINITE) == WAIT_OBJECT_0 + 1) {
        const auto bytes = process->out().Read();
        if (!bytes) return {};  // macOS turned off, or another person has logged in
        heard += *bytes;
        std::size_t begin = 0;
        for (std::size_t end; (end = heard.find('\n', begin)) != heard.npos; begin = end + 1) hear(std::string_view(heard).substr(begin, end - begin));
        heard.erase(0, begin);
    }
    process->in().Finish();
    while (WaitForSingleObject(process->out().readable(), kFarewellMs) == WAIT_OBJECT_0 && process->out().Read()) {}
    return {};
}

}  // namespace WM::Bridges
