// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "input/Typist.h"
#include <array>
#include <cwctype>
#include <format>
#include <string_view>

namespace WM::Input {
namespace {

constexpr std::uint16_t kFirstKey = 0x04, kShift = 0xE1, kCommand = 0xE3;
constexpr DWORD kPaceMs = 15;  // between two events, as a very fast typist

// USB HID usages from 0x04 in the US layout, without and with Shift; '\x01' has no character.
constexpr std::wstring_view kPlain = L"abcdefghijklmnopqrstuvwxyz1234567890\r\x1b\b\t -=[]\\\x01;'`,./";
constexpr std::wstring_view kShifted = L"ABCDEFGHIJKLMNOPQRSTUVWXYZ!@#$%^&*()\x01\x01\x01\x01\x01_+{}|\x01:\"~<>?";
static_assert(kPlain.size() == kShifted.size());

constexpr std::uint32_t kPlaces = 1001;    // 0 to 1000 thousandths
constexpr DWORD kClickMs = 60;             // the pointer rests before the click, and the button is held

constexpr std::size_t kMaxScript = 1u << 15;  // characters

std::wstring PipeName() {
    DWORD session = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &session);
    return std::format(LR"(\\.\pipe\WSmacOS-type-{})", session);
}

struct Stroke {
    std::uint16_t key;
    bool shift, command;
};

std::optional<std::vector<Stroke>> Strokes(std::wstring_view text) {
    std::vector<Stroke> list;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const bool chord = text[i] == L'^' && i + 1 < text.size();
        const wchar_t c = chord ? static_cast<wchar_t>(std::towlower(text[++i])) : text[i] == L'|' ? L'\r' : text[i];
        if (const auto at = kPlain.find(c); c != 1 && at != kPlain.npos) list.push_back({static_cast<std::uint16_t>(kFirstKey + at), chord, chord});
        else if (const auto up = kShifted.find(c); c != 1 && up != kShifted.npos) list.push_back({static_cast<std::uint16_t>(kFirstKey + up), true, false});
        else return std::nullopt;
    }
    return list;
}

}  // namespace

std::optional<std::vector<TypedStep>> ParseScript(const std::wstring& script) {
    std::vector<TypedStep> steps;
    // The number at `at`, which moves behind it.
    const auto number = [&](std::size_t& at) -> std::optional<std::uint32_t> {
        std::uint32_t value = 0;
        const std::size_t begin = at;
        for (; at < script.size() && std::iswdigit(script[at]) && value <= 100'000; ++at) value = value * 10 + (script[at] - L'0');
        return at == begin ? std::nullopt : std::optional(value);
    };
    for (std::size_t at = 0; at < script.size();) {
        const std::size_t end = std::min(script.find(L';', at), script.size());
        const auto second = number(at);
        if (!second || at >= end) return std::nullopt;
        TypedStep step{*second, {}, {}};
        if (script[at] == L'@') {
            const auto x = number(++at);
            if (!x || at >= end || script[at] != L',') return std::nullopt;
            const auto y = number(++at);
            if (!y || at != end || *x >= kPlaces || *y >= kPlaces) return std::nullopt;
            step.click = {*x, *y};
        } else {
            if (script[at] != L':') return std::nullopt;
            step.text = script.substr(at + 1, end - at - 1);
            if (!Strokes(step.text)) return std::nullopt;
        }
        steps.push_back(std::move(step));
        at = end + 1;
    }
    return steps;
}

Result<> Typist::Open() {
    return m_server.Open(PipeName(), L"D:P(A;;GA;;;SY)(A;;GA;;;BA)", PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE);
}

void Typist::Start(std::vector<TypedStep> first) {
    m_thread = std::jthread([this, first = std::move(first)] { Work(first); });
}

void Typist::Work(const std::vector<TypedStep>& first) {
    if (!Type(first)) return;
    std::wstring script(kMaxScript, L'\0');
    while (m_server.Accept()) {
        const DWORD bytes = m_server.Read(std::as_writable_bytes(std::span(script)));
        const auto steps = ParseScript(script.substr(0, bytes / sizeof(wchar_t)));
        const std::array answer{std::byte{bytes && steps && Type(*steps)}};
        if (m_server.Write(answer)) (void)m_server.Read(std::as_writable_bytes(std::span(script)));  // the client has the answer once it hangs up
        m_server.Drop();
    }
}

Result<> TypeOnMachine(const std::wstring& script) {
    std::byte answer{};
    DWORD bytes = 0;
    if (!CallNamedPipeW(PipeName().c_str(), const_cast<wchar_t*>(script.data()), static_cast<DWORD>(script.size() * sizeof(wchar_t)), &answer, sizeof answer,
                        &bytes, NMPWAIT_WAIT_FOREVER))
        return Fail(ErrorText(L"type", GetLastError()));
    if (answer == std::byte{}) return Fail(L"The machine did not type the whole script");
    return {};
}

// False when the machine ends first.
bool Typist::Type(const std::vector<TypedStep>& steps) {
    const ULONGLONG begin = GetTickCount64();
    const auto wait = [&](DWORD ms) { return WaitForSingleObject(m_server.ended(), ms) == WAIT_TIMEOUT; };
    for (const TypedStep& step : steps) {
        const ULONGLONG due = begin + step.second * 1000ull, now = GetTickCount64();
        if (due > now && !wait(static_cast<DWORD>(due - now))) return false;
        if (step.click)
            for (const std::uint32_t buttons : {0u, 1u, 0u}) {
                m_device.Pointer(step.click->first, step.click->second, kPlaces, kPlaces, buttons);
                if (!wait(kClickMs)) return false;
            }
        for (const Stroke& stroke : Strokes(step.text).value_or(std::vector<Stroke>{})) {
            if (stroke.command) m_device.Key(kCommand, true);
            if (stroke.shift) m_device.Key(kShift, true);
            m_device.Key(stroke.key, true);
            if (!wait(kPaceMs)) return false;
            m_device.Key(stroke.key, false);
            if (stroke.shift) m_device.Key(kShift, false);
            if (stroke.command) m_device.Key(kCommand, false);
            if (!wait(kPaceMs)) return false;
        }
    }
    return true;
}

}  // namespace WM::Input
