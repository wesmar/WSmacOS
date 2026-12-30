// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "bridges/Drive.h"
#include "bridges/DriveLetter.h"
#include "resources/resource.h"
#include "share/Names.h"
#include "support/Text.h"
#include <Windows.h>
#include <bcrypt.h>
#include <algorithm>
#include <array>
#include <format>
#include <iterator>
#include <optional>
#include <span>
#include <utility>

#pragma comment(lib, "bcrypt.lib")

namespace WM::Bridges {
namespace {

constexpr wchar_t kShare[] = L"macOS";
constexpr DWORD kAgainMs = 1000, kLongestMs = 8000;
// While macOS logs the user in, a hundred programs want its processors. Its service for passwords, a modest one, gets
// nothing for up to half a minute with two processors, and macOS writes the keys of the account anew in that time.
constexpr ULONGLONG kPatienceMs = 300'000;
constexpr DWORD kFarewellMs = 5000;  // for macOS to put its settings back
constexpr DWORD kRestMs = 3000;

// 160 random bits.
std::wstring NewPassword() {
    std::array<BYTE, 20> bytes{};
    if (!BCRYPT_SUCCESS(BCryptGenRandom(nullptr, bytes.data(), static_cast<ULONG>(bytes.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG))) return {};
    std::wstring password;
    for (const BYTE byte : bytes) password += std::format(L"{:02x}", byte);
    return password;
}

// What a server of SMB keeps of a password: MD4 of its UTF-16.
std::string NtHash(std::wstring& password) {
    std::array<BYTE, 16> hash{};
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    if (password.empty() || !BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_MD4_ALGORITHM, nullptr, 0))) return {};
    const bool made = BCRYPT_SUCCESS(BCryptHash(
        algorithm, nullptr, 0, reinterpret_cast<PUCHAR>(password.data()), static_cast<ULONG>(password.size() * sizeof(wchar_t)), hash.data(),
        static_cast<ULONG>(hash.size())));
    BCryptCloseAlgorithmProvider(algorithm, 0);
    return made ? Base64({reinterpret_cast<const char*>(hash.data()), hash.size()}) : std::string();
}

// Until the script is done.
void Listen(const Guest::Process& script) {
    while (WaitForSingleObject(script.out().readable(), kFarewellMs) == WAIT_OBJECT_0 && script.out().Read()) {}
}

}  // namespace

Result<> Drive::Open() {
    m_end.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    m_turn.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    m_rested.reset(CreateEventW(nullptr, TRUE, TRUE, nullptr));
    if (!m_end || !m_turn || !m_rested) return Fail(ErrorText(Text::Get(IDS_ERR_DEVICE), GetLastError()));
    m_thread = std::jthread([this] { Work(); });
    return {};
}

Drive::~Drive() {
    if (m_end) SetEvent(m_end.get());  // the thread joins
}

void Drive::Rest(bool resting) {
    m_resting = resting;
    SetEvent(m_turn.get());
    if (resting) WaitForSingleObject(m_rested.get(), kRestMs);
}

std::wstring Drive::Find(std::wstring_view file) const {
    std::wstring place;
    {
        const std::scoped_lock guard(m_lock);
        if (m_letter.empty() || !file.starts_with(m_home)) return {};
        file.remove_prefix(m_home.size());
        place = m_letter + L'\\';
    }
    // A name that Windows does not allow is another one on the drive.
    const auto cut = [&] { return place.ends_with(L'.') || place.ends_with(L' '); };
    if (file.find_first_of(LR"(\:*?"<>|)") != file.npos) return {};
    for (const wchar_t c : file) {
        if (c == L'/' && cut()) return {};
        place += c == L'/' ? L'\\' : c;
    }
    place = Share::Compose(place);  // Explorer gives a copy the name that it is asked with
    return cut() || GetFileAttributesW(place.c_str()) == INVALID_FILE_ATTRIBUTES ? std::wstring() : place;
}

bool Drive::Wait(HANDLE event) const {
    const HANDLE events[]{m_end.get(), event};
    return WaitForMultipleObjects(static_cast<DWORD>(std::size(events)), events, FALSE, INFINITE) == WAIT_OBJECT_0 + 1;
}

void Drive::Work() {
    SetThreadDescription(GetCurrentThread(), L"WSmacOS drive");
    DriveLetter::Forget();
    do {
        if (!Wait(m_agent.listening())) return;
        if (m_wanted) Serve();
        else if (auto script = Script()) {
            script->in().Finish();
            Listen(*script);
        }
    } while (m_wanted && Wait(m_agent.silent()));
}

Result<Guest::Process> Drive::Script() const {
    // Not as an argument: `ps` would show the whole text.
    return Guest::Process::Start(
        m_agent, m_sockets,
        {.words = {L"/bin/bash", L"-c", L"script=$SCRIPT; unset SCRIPT; eval \"$script\"", L"drive", kShare},
         .environment = {L"PATH=/usr/bin:/bin:/usr/sbin:/sbin", L"SCRIPT=" + FromUtf8(EmbeddedText(IDR_DRIVE))},
         .terminal = {}});
}

void Drive::Serve() {
    const auto say = [&](std::wstring text) { if (m_log) m_log(std::move(text)); };
    std::wstring password = NewPassword();
    const std::string hash = NtHash(password);
    if (hash.empty()) return say(Text::Format(IDS_LOG_NO_DRIVE, L"MD4"));
    auto process = Script();
    if (!process) return say(Text::Format(IDS_LOG_NO_DRIVE, process.error()));
    process->in().Write(hash + "\n");

    std::optional<DriveLetter> drive;
    std::wstring remote, user;  // empty: the server is not there yet
    m_resting = false;
    ULONGLONG since = 0, due = 0;  // the first try, and the next one; 0: there is none
    DWORD wait = 0;
    std::wstring told;
    const auto place = [&](std::wstring letter) {
        const std::scoped_lock guard(m_lock);
        m_letter = std::move(letter);
        m_home = std::format(L"/Users/{}/", user);  // elsewhere nothing will be found
    };
    const auto leave = [&](DWORD patience) {
        due = 0;
        place({});
        if (drive) drive->Hurry(patience);
        drive.reset();
        SetEvent(m_rested.get());
    };
    const auto attempt = [&] {
        due = 0;
        if (drive || remote.empty() || m_resting) return;
        auto mapped = DriveLetter::Map(remote, user, password, kShare);
        if (mapped) {
            drive.emplace(std::move(*mapped));
            ResetEvent(m_rested.get());
            place(drive->letter());
            return say(Text::Format(IDS_LOG_DRIVE, drive->letter()));
        }
        const ULONGLONG now = GetTickCount64();
        if (now - since > kPatienceMs) return say(Text::Format(IDS_LOG_NO_DRIVE, mapped.error()));
        if (told != mapped.error()) say(L"drive: not yet: " + mapped.error());
        told = std::move(mapped.error());
        due = now + wait;
        wait = std::min(wait * 2, kLongestMs);
    };
    const auto arrive = [&] {
        since = GetTickCount64();
        wait = kAgainMs;
        told.clear();
        attempt();
    };
    // "at <address> <user>", "leaves" (macOS begins to turn off; "at" again: it stays on), "note: <for the log>", or what
    // went wrong.
    const auto hear = [&](const std::wstring& said) {
        const std::size_t space = said.rfind(L' ');
        if (said == L"leaves") return leave(DriveLetter::kLeavingMs);
        if (said.starts_with(L"note: ")) return say(L"macOS: " + said.substr(6));
        if (!said.starts_with(L"at ") || space < 3) return say(Text::Format(IDS_LOG_NO_DRIVE, said));
        remote = std::format(LR"(\\{}\{})", said.substr(3, space - 3), kShare);
        user = said.substr(space + 1);
        arrive();
    };

    enum : DWORD { kEnd, kTurn, kSaid };
    const HANDLE events[]{m_end.get(), m_turn.get(), process->out().readable()};
    std::string line;
    bool gone = false;
    const auto left = [&] {
        const ULONGLONG now = GetTickCount64();
        return !due ? INFINITE : due > now ? static_cast<DWORD>(due - now) : 0;
    };
    for (DWORD event = kEnd; !gone && (event = WaitForMultipleObjects(static_cast<DWORD>(std::size(events)), events, FALSE, left()) - WAIT_OBJECT_0) != kEnd;) {
        if (event == WAIT_TIMEOUT) {
            attempt();
            continue;
        }
        if (event == kTurn) {
            m_resting ? leave(DriveLetter::kLeavingMs) : arrive();
            continue;
        }
        const auto bytes = process->out().Read();
        if (!bytes) gone = true;  // macOS turned off
        else
            for (const char c : *bytes)
                if (c != '\n') line += c;
                else hear(FromUtf8(std::exchange(line, {})));
    }
    // Before the server goes.
    leave(gone || WaitForSingleObject(m_agent.listening(), 0) != WAIT_OBJECT_0 ? DriveLetter::kGoneMs : INFINITE);
    process->in().Finish();
    Listen(*process);
}

}  // namespace WM::Bridges
