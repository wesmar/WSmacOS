// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "app/Shell.h"
#include "guest/Remote.h"
#include "support/Text.h"
#include <Windows.h>
#include <algorithm>
#include <array>
#include <cstdlib>
#include <memory>
#include <optional>
#include <span>
#include <thread>
#include <vector>

namespace WM::Cli {
namespace {

using Guest::Part;

// The console as macOS expects a terminal: keys and pictures of text pass through as they are.
class RawConsole {
public:
    RawConsole() {
        GetConsoleMode(m_in, &m_inMode);
        GetConsoleMode(m_out, &m_outMode);
        m_page = GetConsoleOutputCP();
        SetConsoleMode(m_in, ENABLE_VIRTUAL_TERMINAL_INPUT | ENABLE_WINDOW_INPUT | ENABLE_EXTENDED_FLAGS);
        SetConsoleMode(m_out, ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING | DISABLE_NEWLINE_AUTO_RETURN);
        SetConsoleOutputCP(CP_UTF8);
    }
    ~RawConsole() {
        SetConsoleMode(m_in, m_inMode);
        SetConsoleMode(m_out, m_outMode);
        SetConsoleOutputCP(m_page);
    }
    RawConsole(const RawConsole&) = delete;
    RawConsole& operator=(const RawConsole&) = delete;

private:
    HANDLE m_in = GetStdHandle(STD_INPUT_HANDLE), m_out = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD m_inMode = 0, m_outMode = 0;
    UINT m_page = 0;
};

std::optional<Guest::Size> ConsoleSize() {
    CONSOLE_SCREEN_BUFFER_INFO info{};
    if (!GetConsoleScreenBufferInfo(GetStdHandle(STD_OUTPUT_HANDLE), &info)) return std::nullopt;
    return Guest::Size{
        static_cast<std::uint16_t>(info.srWindow.Right - info.srWindow.Left + 1), static_cast<std::uint16_t>(info.srWindow.Bottom - info.srWindow.Top + 1)};
}

void SendKeys(Guest::Remote& line, HANDLE end) {
    const HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    std::array<INPUT_RECORD, 256> records;
    std::wstring half;  // the first part of a character of two
    for (const HANDLE events[]{end, in}; WaitForMultipleObjects(static_cast<DWORD>(std::size(events)), events, FALSE, INFINITE) == WAIT_OBJECT_0 + 1;) {
        DWORD count = 0;
        if (!ReadConsoleInputW(in, records.data(), static_cast<DWORD>(records.size()), &count)) return;
        std::wstring keys = std::exchange(half, {});
        bool resized = false;
        for (const INPUT_RECORD& record : std::span(records).first(count)) {
            if (record.EventType == WINDOW_BUFFER_SIZE_EVENT) resized = true;
            if (record.EventType != KEY_EVENT) continue;
            const KEY_EVENT_RECORD& key = record.Event.KeyEvent;
            // A character of an Alt code comes when Alt goes up.
            if (key.uChar.UnicodeChar && (key.bKeyDown || key.wVirtualKeyCode == VK_MENU))
                keys.append(std::max<WORD>(key.wRepeatCount, 1), key.uChar.UnicodeChar);
        }
        if (!keys.empty() && IS_HIGH_SURROGATE(keys.back())) {
            half = keys.back();
            keys.pop_back();
        }
        if (resized)
            if (const auto size = ConsoleSize(); size && !line.Say(Part::Resize, Guest::WriteSize(*size))) return;
        const std::string bytes = ToUtf8(keys);
        for (std::string_view rest = bytes; !rest.empty(); rest.remove_prefix(std::min(rest.size(), Guest::kLongestPart)))
            if (!line.Say(Part::Input, rest.substr(0, Guest::kLongestPart))) return;
    }
}

void SendFile(Guest::Remote& line) {
    std::string bytes(Guest::kLongestPart, '\0');
    for (DWORD count = 0; ReadFile(GetStdHandle(STD_INPUT_HANDLE), bytes.data(), static_cast<DWORD>(bytes.size()), &count, nullptr) && count;)
        if (!line.Say(Part::Input, std::string_view(bytes).substr(0, count))) return;
    (void)line.Say(Part::InputEnd);
}

void Put(DWORD handle, std::string_view bytes) {
    for (DWORD count = 0; !bytes.empty() && WriteFile(GetStdHandle(handle), bytes.data(), static_cast<DWORD>(bytes.size()), &count, nullptr) && count;)
        bytes.remove_prefix(count);
}

}  // namespace

Result<int> RunShell(std::wstring text, bool root) {
    // The thread of the input may wait for a key or a file that never comes: it is left behind.
    struct Shared {
        Guest::Remote line;
        KernelHandle end{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    };
    const auto shared = std::make_shared<Shared>();
    Guest::Remote& line = shared->line;
    DWORD mode = 0;
    const bool keys = GetConsoleMode(GetStdHandle(STD_INPUT_HANDLE), &mode) != FALSE;
    Guest::StartRequest request{std::move(text), root, {}};
    if (keys) request.terminal = ConsoleSize();
    if (auto opened = line.Open(request); !opened) return Fail(opened.error());

    std::optional<RawConsole> raw;
    if (request.terminal) raw.emplace();
    std::thread([shared, terminal = request.terminal.has_value()] { terminal ? SendKeys(shared->line, shared->end.get()) : SendFile(shared->line); }).detach();
    Result<int> result = Fail(Text::Get(IDS_NO_AGENT));
    for (std::string part; !(part = line.Hear()).empty();) {
        const std::string_view rest = std::string_view(part).substr(1);
        const Part kind = static_cast<Part>(part[0]);
        if (kind == Part::Output) Put(STD_OUTPUT_HANDLE, rest);
        if (kind == Part::Error) Put(STD_ERROR_HANDLE, rest);
        if (kind == Part::Exit) result = std::atoi(std::string(rest).c_str());
        if (kind == Part::Failure) result = Fail(FromUtf8(rest));
        if (kind == Part::Exit || kind == Part::Failure) break;
    }
    SetEvent(shared->end.get());
    return result;
}

}  // namespace WM::Cli
