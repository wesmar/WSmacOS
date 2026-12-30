// WSmacOS © 2026 Marek Wesołowski - wesmar
#include <winsock2.h>
#include <ws2ipdef.h>
#include <iphlpapi.h>
#include "setup/Update.h"
#include "net/Http.h"
#include "support/Config.h"
#include "support/Json.h"
#include "support/Settings.h"
#include "support/Signature.h"
#include "support/Text.h"
#include <KnownFolders.h>
#include <algorithm>
#include <chrono>
#include <format>

#pragma comment(lib, "iphlpapi.lib")

namespace WM::Setup::Update {
namespace fs = std::filesystem;
namespace {

constexpr wchar_t kAutomatic[] = L"UpdateCheck", kFound[] = L"UpdateVersion", kChecked[] = L"UpdateChecked";  // minutes since 1970
constexpr wchar_t kSource[] = L"UpdateSource";  // an address like Config::kReleases, for tests: the signature counts there too
constexpr wchar_t kFolder[] = L"update";        // in the folder of the program, where only administrators write
constexpr DWORD kDay = 24 * 60, kHour = 60;
constexpr std::size_t kLargestSetup = 1u << 30;

struct Release {
    std::wstring version, setup;
    Net::Chunk whole;
};

DWORD Minutes() { return static_cast<DWORD>(std::chrono::floor<std::chrono::minutes>(std::chrono::system_clock::now()).time_since_epoch().count()); }

std::wstring Source() { return Settings::Read(kSource, Config::kReleases) + L"latest/download/"; }

// "0.10.0" is newer than "0.9.3". Nothing else than numbers and dots is a version.
bool Newer(std::wstring_view version) {
    const auto parts = [](std::wstring_view text) {
        std::array<unsigned, 4> numbers{};
        std::size_t at = 0;
        for (const wchar_t c : text) {
            if (c == L'.' && at + 1 < numbers.size()) ++at;
            else if (c >= L'0' && c <= L'9' && numbers[at] < 100'000'000) numbers[at] = numbers[at] * 10 + (c - L'0');
            else return std::array<unsigned, 4>{};
        }
        return numbers;
    };
    return parts(version) > parts(Config::kAppVersion);
}

Result<Release> Latest(std::stop_token stop) {
    const auto answer = Net::Fetch({.url = Source() + Config::kReleaseFile}, 1u << 16, stop);
    if (!answer) return Fail(answer.error());
    const auto json = Json::Parse(answer->body);
    if (!json) return Fail(json.error());
    const auto version = json->RequireString(L"version"), setup = json->RequireString(L"setup"), hash = json->RequireString(L"sha256");
    const auto bytes = json->RequireUInt(L"bytes");
    for (const auto* text : {&version, &setup, &hash})
        if (!*text) return Fail(text->error());
    if (!bytes) return Fail(bytes.error());
    Release release{*version, *setup, {.bytes = static_cast<std::uint32_t>(std::min<std::uint64_t>(*bytes, kLargestSetup))}};
    if (hash->size() != release.whole.sha256.size() * 2 || release.setup.find_first_of(L"/\\:") != std::wstring::npos) return Fail(Text::Get(IDS_UPDATE_BAD));
    for (std::size_t i = 0; i < release.whole.sha256.size(); ++i)
        release.whole.sha256[i] = static_cast<std::uint8_t>(std::wcstoul(hash->substr(i * 2, 2).c_str(), nullptr, 16));
    return release;
}

fs::path OwnFolder() { return fs::path(ModulePath()).parent_path(); }

bool Online() {
    NL_NETWORK_CONNECTIVITY_HINT hint{};
    return GetNetworkConnectivityHint(&hint) == NO_ERROR && hint.ConnectivityLevel == NetworkConnectivityLevelHintInternetAccess;
}

}  // namespace

std::wstring Known() {
    std::wstring version = Settings::Read(kFound);
    return Newer(version) ? version : std::wstring();
}

bool Automatic() { return Settings::ReadDword(kAutomatic, 1) != 0; }
void SetAutomatic(bool on) { Settings::WriteDword(kAutomatic, on); }

Result<std::wstring> Ask(std::stop_token stop) {
    const auto latest = Latest(stop);
    if (!latest) return Fail(latest.error());
    Settings::Write(kFound, Newer(latest->version) ? latest->version : std::wstring());
    Settings::WriteDword(kChecked, Minutes());
    return Known();
}

bool CanInstall() {
    std::error_code ignored;
    return IsElevated() && fs::equivalent(OwnFolder(), KnownFolder(FOLDERID_ProgramFiles) / Config::kAppTitle, ignored) && Signature::Signed();
}

std::wstring Page() { return Settings::Read(kSource, Config::kReleases) + L"latest"; }

Result<> Install(const ProgressFn& progress, const LogFn& log, std::stop_token stop) {
    const auto latest = Latest(stop);
    if (!latest) return Fail(latest.error());
    if (!Newer(latest->version)) return Fail(Text::Get(IDS_UPDATE_NONE));
    if (!CanInstall()) return Fail(Text::Format(IDS_UPDATE_BY_HAND, Page()));
    std::error_code error;
    const fs::path folder = OwnFolder() / kFolder, setup = folder / std::format(L"WSmacOS-{}.msi", latest->version);
    fs::create_directory(folder, error);
    constexpr int kAttempts = 5;
    if (auto loaded = Net::Download({.url = Source() + latest->setup}, setup, {latest->whole}, kAttempts, progress, log, stop); !loaded) return loaded;
    // Nobody changes the file any more from here on.
    FileHandle checked(CreateFileW(setup.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr));
    if (!checked) return Fail(ErrorText(setup.wstring(), GetLastError()));
    if (!Signature::FromOurPublisher(setup, checked.get())) {
        checked.reset();
        fs::remove_all(folder, error);
        return Fail(Text::Get(IDS_UPDATE_SIGNATURE));
    }
    const std::wstring installer = (KnownFolder(FOLDERID_System) / L"msiexec.exe").wstring();
    std::wstring line = std::format(L"\"{}\" /i \"{}\" /passive /norestart OPENAGAIN=1", installer, setup.wstring());
    STARTUPINFOW startup{.cb = sizeof startup};
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(installer.c_str(), line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process))
        return Fail(ErrorText(installer, GetLastError()));
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return {};
}

void Tidy() {
    std::error_code ignored;
    if (CanInstall()) fs::remove_all(OwnFolder() / kFolder, ignored);
}

Checks::Checks(ToldFn told) : m_told(std::move(told)), m_now(CreateEventW(nullptr, FALSE, FALSE, nullptr)), m_end(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {
    if (m_now && m_end) m_thread = std::jthread([this](std::stop_token stop) { Work(stop); });
}

Checks::~Checks() {
    m_thread.request_stop();  // a check that is under way gives up
    if (m_end) SetEvent(m_end.get());
}

void Checks::Work(std::stop_token stop) const {
    const KernelHandle network(CreateEventW(nullptr, FALSE, FALSE, nullptr)), due(CreateWaitableTimerW(nullptr, FALSE, nullptr));
    if (!network || !due) return;
    const auto wait = [&](DWORD minutes) {
        LARGE_INTEGER time{.QuadPart = -600'000'000ll * minutes};
        SetWaitableTimer(due.get(), &time, 0, nullptr, nullptr, FALSE);
    };
    // Told at once how things stand, then of every change.
    HANDLE notices = nullptr;
    NotifyNetworkConnectivityHintChange([](void* event, NL_NETWORK_CONNECTIVITY_HINT) { SetEvent(event); }, network.get(), TRUE, &notices);
    const ScopeExit end([&] { if (notices) CancelMibChangeNotify2(notices); });
    const HANDLE events[] = {m_end.get(), m_now.get(), network.get(), due.get()};
    bool answered = false;  // since the program was opened: then it always asks, whatever another version of it found today
    for (;;) {
        const DWORD event = WaitForMultipleObjects(static_cast<DWORD>(std::size(events)), events, FALSE, INFINITE);
        if (event == WAIT_OBJECT_0 || event == WAIT_FAILED) return;
        const bool asked = event == WAIT_OBJECT_0 + 1;
        const DWORD now = Minutes(), last = Settings::ReadDword(kChecked, 0), passed = now - last;  // a clock set back counts as a long time
        if (!asked && (!Automatic() || !Online())) {
            wait(kDay);
            continue;
        }
        if (!asked && answered && passed < kDay) {
            wait(kDay - passed);
            continue;
        }
        const std::wstring before = Known();
        auto version = Ask(stop);
        if (stop.stop_requested()) return;
        answered = answered || version;
        wait(version ? kDay : kHour);
        if (asked || (version && *version != before)) m_told(std::move(version), asked);
    }
}

}  // namespace WM::Setup::Update
