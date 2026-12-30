// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "support/Redactor.h"
#include "support/Common.h"
#include <Windows.h>
#include <algorithm>
#include <cctype>

namespace WM {
namespace {

bool Word(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || static_cast<unsigned char>(c) >= 0x80; }

// Whole words only: a user called "max" does not take "maximum" along.
void Replace(std::string& text, const std::string& what, std::string_view with) {
    if (what.size() < 2) return;
    for (std::size_t at = 0; (at = text.find(what, at)) != std::string::npos;) {
        const std::size_t end = at + what.size();
        if ((at && Word(text[at - 1])) || (end < text.size() && Word(text[end]))) at = end;
        else {
            text.replace(at, what.size(), with);
            at += with.size();
        }
    }
}

// Whether 12 hexadecimal digits in pairs begin here: "00-15-5D-12-34-56".
bool IsAddress(std::string_view text) {
    if (text.size() < 17 || (text[2] != '-' && text[2] != ':') || (text.size() > 17 && (Word(text[17]) || text[17] == text[2]))) return false;
    for (std::size_t i = 0; i < 17; ++i)
        if (i % 3 == 2 ? text[i] != text[2] : !std::isxdigit(static_cast<unsigned char>(text[i]))) return false;
    return true;
}

// These names tell nothing about a person, but are words of the logs.
bool Private(const std::string& name) {
    constexpr const char* kUsual[] = {"administrator", "admin", "user", "owner", "guest", "root", "windows", "pc", "desktop", "laptop"};
    return std::ranges::none_of(kUsual, [&](const char* usual) { return _stricmp(usual, name.c_str()) == 0; });
}

}  // namespace

Redactor::Redactor() {
    const auto get = [](const wchar_t* name) {
        wchar_t value[256]{};
        GetEnvironmentVariableW(name, value, static_cast<DWORD>(std::size(value)));
        return ToUtf8(value);
    };
    m_user = get(L"USERNAME");
    m_computer = get(L"COMPUTERNAME");
    if (!Private(m_user)) m_user.clear();
    if (!Private(m_computer)) m_computer.clear();
}

std::string Redactor::operator()(std::string_view from) const {
    std::string text;
    text.reserve(from.size());
    constexpr std::string_view kUsers = "Users", kSid = "S-1-5-21-", kEnds = "\\/\"'<>|\r\n";
    for (std::size_t at = 0; at < from.size();) {
        const std::string_view rest = from.substr(at);
        const char before = at ? from[at - 1] : ' ';
        if (std::isxdigit(static_cast<unsigned char>(from[at])) && !Word(before) && before != '-' && before != ':' && IsAddress(rest)) {
            text += "<address>";
            at += 17;
        } else if (rest.starts_with(kSid)) {
            text += "<sid>";
            at += kSid.size();
            while (at < from.size() && (std::isdigit(static_cast<unsigned char>(from[at])) || from[at] == '-')) ++at;
        } else if (rest.starts_with(kUsers) && (before == '\\' || before == '/')) {  // the folder of a user, of Windows and macOS
            std::size_t name = kUsers.size();
            while (name < rest.size() && (rest[name] == '\\' || rest[name] == '/')) ++name;
            text += rest.substr(0, name);
            at += name;
            if (name == kUsers.size()) continue;
            const std::size_t end = std::min(from.find_first_of(kEnds, at), from.size());
            const std::string_view who = from.substr(at, end - at);
            // A path that ends with the name: other words may follow, and a name may have spaces.
            const bool last = end == from.size() || (from[end] != '\\' && from[end] != '/');
            const std::size_t length = last && (m_user.empty() || !who.starts_with(m_user)) ? std::min(who.find(' '), who.size())
                                       : last                                               ? m_user.size()
                                                                                            : who.size();
            if (length && who.substr(0, length) != "Shared") text += "<user>";
            else text += who.substr(0, length);
            at += length;
        } else {
            text += from[at++];
        }
    }
    Replace(text, m_user, "<user>");
    Replace(text, m_computer, "<computer>");
    for (const std::string& number : m_numbers) Replace(text, number, "<number>");
    return text;
}

}  // namespace WM
