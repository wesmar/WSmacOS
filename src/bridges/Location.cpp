// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "bridges/Location.h"
#include "resources/resource.h"
#include "support/Consent.h"
#include "support/Journal.h"
#include "support/Text.h"
#include <Windows.h>
#include <objbase.h>
#include <winrt/Windows.Devices.Geolocation.h>
#include <winrt/Windows.Foundation.h>
#include <algorithm>
#include <cmath>
#include <format>
#include <functional>
#include <iterator>
#include <mutex>
#include <numbers>
#include <optional>
#include <utility>

namespace WM::Bridges {
namespace {

using winrt::Windows::Devices::Geolocation::GeolocationAccessStatus;
using winrt::Windows::Devices::Geolocation::Geolocator;
using winrt::Windows::Devices::Geolocation::PositionChangedEventArgs;
using winrt::Windows::Devices::Geolocation::PositionStatus;
using winrt::Windows::Devices::Geolocation::StatusChangedEventArgs;

constexpr wchar_t kCapability[] = L"location";
constexpr std::uint32_t kAccuracyMeters = 100;  // wished; without a word Windows is content with less
constexpr double kStepMeters = 250;             // macOS's service starts anew for each step
constexpr DWORD kFarewellMs = 5000;

struct Place {
    double latitude = 0, longitude = 0, accuracy = 0;  // degrees, meters
};

double Meters(const Place& a, const Place& b) {
    constexpr double kDegree = 111'195, kRadians = std::numbers::pi / 180;
    const double turn = std::remainder(b.longitude - a.longitude, 360.0);  // across the date line, too
    return kDegree * std::hypot(b.latitude - a.latitude, turn * std::cos((a.latitude + b.latitude) / 2 * kRadians));
}

// Worth telling: it is somewhere else, or known much better.
bool Differs(const Place& before, const Place& now) { return Meters(before, now) > std::max(kStepMeters, now.accuracy) || now.accuracy * 2 < before.accuracy; }

// Windows' search for the position, for as long as it lives. `news` is set when Look() may say something new.
class Finder {
public:
    struct State {
        bool refused = false;
        std::optional<Place> place;
    };

    explicit Finder(HANDLE news) : m_all(std::make_shared<All>()) {
        if (!DuplicateHandle(GetCurrentProcess(), news, GetCurrentProcess(), m_all->news.put(), 0, FALSE, DUPLICATE_SAME_ACCESS)) return;
        try {
            // Windows may ask the person first.
            Geolocator::RequestAccessAsync().Completed([all = m_all](const auto& asked, auto) {
                try {
                    if (asked.GetResults() == GeolocationAccessStatus::Allowed) all->Search();
                    else all->Refuse();
                } catch (const winrt::hresult_error& error) { all->Fail(error); }
            });
        } catch (const winrt::hresult_error& error) { m_all->Fail(error); }
    }
    ~Finder() { m_all->End(); }
    Finder(const Finder&) = delete;
    Finder& operator=(const Finder&) = delete;

    [[nodiscard]] State Look() const {
        const std::scoped_lock guard(m_all->mutex);
        return m_all->state;
    }

private:
    // Threads of Windows come in at any time, also when nobody searches any more.
    struct All : std::enable_shared_from_this<All> {
        void Search() {
            Geolocator searcher;
            searcher.DesiredAccuracyInMeters(kAccuracyMeters);
            searcher.MovementThreshold(kStepMeters);
            const winrt::event_token status = searcher.StatusChanged([all = shared_from_this()](auto&&, const StatusChangedEventArgs& news) {
                Journal::Write(std::format(L"location: status {} of Windows", static_cast<int>(news.Status())));
                if (news.Status() == PositionStatus::Disabled) all->Refuse();
            });
            const winrt::event_token position = searcher.PositionChanged([all = shared_from_this()](auto&&, const PositionChangedEventArgs& news) {
                const auto found = news.Position().Coordinate();
                const auto point = found.Point().Position();
                const std::scoped_lock guard(all->mutex);
                all->state = {.refused = false, .place = Place{point.Latitude, point.Longitude, found.Accuracy()}};
                SetEvent(all->news.get());
            });
            std::function<void()> last = [searcher, status, position] {
                searcher.StatusChanged(status);
                searcher.PositionChanged(position);
            };
            {
                const std::scoped_lock guard(mutex);
                if (!ended) std::swap(last, stop);
            }
            if (last) last();
        }
        void Refuse() {
            const std::scoped_lock guard(mutex);
            state = {.refused = true, .place = {}};
            SetEvent(news.get());
        }
        void Fail(const winrt::hresult_error& error) const {
            Journal::Write(std::format(L"location: Windows does not search, 0x{:08X}", static_cast<std::uint32_t>(error.code())));
        }
        void End() {
            std::function<void()> last;
            {
                const std::scoped_lock guard(mutex);
                ended = true;
                std::swap(last, stop);
            }
            if (last) last();
        }

        KernelHandle news;
        std::mutex mutex;
        State state;
        bool ended = false;
        std::function<void()> stop;  // the search; none before Windows allowed it
    };
    std::shared_ptr<All> m_all;
};

}  // namespace

Result<> Location::Open() {
    m_end.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!m_end) return Fail(ErrorText(Text::Get(IDS_ERR_DEVICE), GetLastError()));
    m_thread = std::jthread([this] { Work(); });
    return {};
}

Location::~Location() {
    if (m_end) SetEvent(m_end.get());  // the thread joins
}

bool Location::Wait(HANDLE event) const {
    const HANDLE events[]{m_end.get(), event};
    return WaitForMultipleObjects(static_cast<DWORD>(std::size(events)), events, FALSE, INFINITE) == WAIT_OBJECT_0 + 1;
}

void Location::Work() {
    SetThreadDescription(GetCurrentThread(), L"WSmacOS location");
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return;
    do {
        if (!Wait(m_agent.listening())) break;
        Serve();
    } while (m_wanted && Wait(m_agent.silent()));
    CoUninitialize();
}

void Location::Serve() {
    auto process = Guest::Process::Start(
        m_agent, m_sockets,
        {.words = {L"/bin/bash", L"-c", FromUtf8(EmbeddedText(IDR_LOCATION)), L"location", m_wanted ? L"on" : L"off"},
         .environment = {L"PATH=/usr/bin:/bin:/usr/sbin:/sbin"},
         .terminal = {}});
    if (!process) return Journal::Write(L"location: " + process.error());

    const KernelHandle news(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    const ConsentWatch consents[]{ConsentWatch(HKEY_LOCAL_MACHINE, kCapability), ConsentWatch(HKEY_CURRENT_USER, kCapability)};
    std::optional<Finder> finder;
    std::optional<Place> given;
    std::wstring consent;  // of Windows, at the last look
    bool asked = false, refused = false;  // by macOS; by Windows
    const auto forget = [&] {
        given.reset();
        process->in().Write("none\n");
    };
    const auto refuse = [&] {
        if (!std::exchange(refused, true) && m_log) m_log(Text::Get(IDS_LOG_LOCATION_BLOCKED));
        forget();
    };
    const auto search = [&] {
        finder.reset();
        consent = Consent(kCapability);
        // Windows does not tell a program that the person has switched the location off: it searches for ever, or even finds it.
        if (consent.contains(L"Deny")) return refuse();
        refused = false;
        finder.emplace(news.get());
    };
    const auto look = [&] {
        if (!finder) return;
        const Finder::State state = finder->Look();
        if (state.refused) return refuse();
        if (!state.place || (given && !Differs(*given, *state.place))) return;
        given = state.place;
        process->in().Write(std::format("{:.5f} {:.5f} {:.0f}\n", given->latitude, given->longitude, std::max(given->accuracy, 1.0)));
        Journal::Write(std::format(L"location: macOS has a position, good to {:.0f} m", given->accuracy));
    };
    const auto hear = [&](std::string_view said) {
        Journal::Write(L"location: Location Services in macOS are " + FromUtf8(said));
        asked = said == "on";
        if (asked) return search();
        finder.reset();
        refused = false;
        forget();
    };

    enum : DWORD { kEnd, kSaid, kNews, kConsent };
    const HANDLE events[]{m_end.get(), process->out().readable(), news.get(), consents[0].changed.get(), consents[1].changed.get()};
    std::string line;
    bool gone = !m_wanted;  // that one only cleans up, and ends by itself
    for (DWORD event = kEnd; !gone &&
                             (event = WaitForMultipleObjects(static_cast<DWORD>(std::size(events)), events, FALSE, INFINITE) - WAIT_OBJECT_0) != kEnd &&
                             event < std::size(events);) {
        if (event == kNews) look();
        else if (event >= kConsent) {
            consents[event - kConsent].Again();
            if (asked && Consent(kCapability) != consent) search();
        } else if (const auto bytes = process->out().Read(); !bytes) gone = true;  // macOS turned off
        else
            for (const char c : *bytes)
                if (c != '\n') line += c;
                else hear(std::exchange(line, {}));
    }
    finder.reset();
    process->in().Finish();
    while (WaitForSingleObject(process->out().readable(), kFarewellMs) == WAIT_OBJECT_0 && process->out().Read()) {}
}

}  // namespace WM::Bridges
