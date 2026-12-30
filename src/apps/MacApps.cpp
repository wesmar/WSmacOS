// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "apps/MacApps.h"
#include "apps/IconFile.h"
#include "guest/Remote.h"
#include "support/Handle.h"
#include "support/Json.h"
#include "support/Text.h"
#include <wincrypt.h>
#include <algorithm>
#include <array>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <optional>

namespace WM::Apps {
namespace {

namespace fs = std::filesystem;

constexpr int kNotTrusted = 9;  // install.sh: the person said no

fs::path ListOf(const fs::path& machine) { return FolderOf(machine) / L"list.json"; }

std::vector<App> Sorted(std::vector<App> apps) {
    std::ranges::sort(apps, [](const App& a, const App& b) {
        return CompareStringEx(
                   LOCALE_NAME_USER_DEFAULT, LINGUISTIC_IGNORECASE | SORT_DIGITSASNUMBERS, a.name.c_str(), -1, b.name.c_str(), -1, nullptr, nullptr, 0) ==
               CSTR_LESS_THAN;
    });
    return apps;
}

// What an identifier may consist of, so that it can name a file as well.
bool Proper(std::wstring_view id) {
    return !id.empty() && id.size() < 200 && id.front() != L'.' &&
           std::ranges::all_of(
               id,
               [](wchar_t c) {
                   return (c >= L'0' && c <= L'9') || (c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z') || c == L'.' || c == L'-' || c == L'_';
               });
}

std::vector<App> Read(const Json::Value& list, const fs::path& machine) {
    std::vector<App> apps;
    for (const Json::Value& item : list[L"apps"].Items()) {
        App app{
            .id = item.StringOr(L"id"),
            .name = item.StringOr(L"name"),
            .version = item.StringOr(L"version"),
            .path = item.StringOr(L"path"),
            .icon = {},
            .apple = item[L"apple"].Bool().value_or(false)};
        if (!Proper(app.id) || app.name.empty() || !app.path.starts_with(L'/')) continue;
        app.icon = FolderOf(machine) / (app.id + L".png");
        apps.push_back(std::move(app));
    }
    return Sorted(std::move(apps));
}

Result<> Write(const fs::path& file, std::string_view bytes) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    out.close();
    return out ? Result<>{} : Fail(ErrorText(file.wstring(), ERROR_WRITE_FAULT));
}

std::string FromBase64(const std::wstring& text) {
    DWORD size = 0;
    if (text.empty() || !CryptStringToBinaryW(text.data(), static_cast<DWORD>(text.size()), CRYPT_STRING_BASE64, nullptr, &size, nullptr, nullptr)) return {};
    std::string bytes(size, '\0');
    if (!CryptStringToBinaryW(
            text.data(), static_cast<DWORD>(text.size()), CRYPT_STRING_BASE64, reinterpret_cast<BYTE*>(bytes.data()), &size, nullptr, nullptr))
        return {};
    return bytes;
}

// The list and the icons, for a time without macOS.
Result<> Keep(const Json::Value& list, const fs::path& machine) {
    std::error_code error;
    fs::create_directories(FolderOf(machine), error);
    if (error) return Fail(ErrorText(FolderOf(machine).wstring(), static_cast<unsigned long>(error.value())));
    Json::Array apps;
    for (const Json::Value& item : list[L"apps"].Items()) {
        Json::Object kept = item.Members();
        if (const std::wstring id = item.StringOr(L"id"); Proper(id))
            if (const std::string icon = FromBase64(item.StringOr(L"icon")); !icon.empty())
                if (auto written = Write(FolderOf(machine) / (id + L".png"), icon); !written) return written;
        kept.erase(L"icon");
        apps.push_back(std::move(kept));
    }
    return Write(ListOf(machine), Json::WriteLine(Json::Object{{L"apps", std::move(apps)}}));
}

std::wstring Trimmed(std::string_view text) {
    while (!text.empty() && static_cast<unsigned char>(text.back()) <= ' ') text.remove_suffix(1);
    return FromUtf8(text.substr(text.rfind('\n') + 1));
}

// The last line that a script wrote about its failure. "busy <name>" is ours, all else comes from macOS.
std::wstring Reason(const Guest::Answer& answer) {
    constexpr std::wstring_view kBusy = L"busy ";
    const std::wstring why = Trimmed(answer.error);
    if (why.starts_with(kBusy)) return Text::Format(IDS_ERR_APP_BUSY, why.substr(kBusy.size()));
    return why.empty() ? std::format(L"macOS: {}", answer.code) : why;
}

Result<> Do(const Guest::StartRequest& request) {
    const auto answer = Guest::RunInMac(request);
    if (!answer) return Fail(answer.error());
    return answer->code ? Fail(Reason(*answer)) : Result<>{};
}

}  // namespace

fs::path FolderOf(const fs::path& machine) { return machine / L"apps"; }

std::vector<App> Known(const fs::path& machine) {
    std::ifstream in(ListOf(machine), std::ios::binary);
    const std::string text{std::istreambuf_iterator<char>(in), {}};
    const auto list = Json::Parse(text);
    return list ? Read(*list, machine) : std::vector<App>();
}

Result<std::vector<App>> Ask(const fs::path& machine, bool icons, std::stop_token stop) {
    std::wstring here;  // the icons that Windows has
    for (const App& app : Known(machine))
        if (IsLarge(app.icon)) here += app.id + L" " + app.version + L"\n";
    const auto answer = Guest::RunInMac(
        {.line = Guest::ScriptLine(L"osascript -l JavaScript -e", EmbeddedText(IDR_APPS), {here, icons ? L"" : L"names"}),
         .root = false,
         .terminal = {},
         .open = {},
         .patient = true},
        {}, stop);
    if (!answer) return Fail(answer.error());
    const auto list = Json::Parse(answer->out);
    if (answer->code || !list || !(*list)[L"apps"].IsArray()) return Fail(Text::Format(IDS_ERR_APPS, Reason(*answer)));
    if (auto kept = Keep(*list, machine); !kept) return Fail(kept.error());
    return Read(*list, machine);
}

const App* Find(const std::vector<App>& apps, std::wstring_view what) {
    const auto same = [&](const std::wstring& text) {
        return CompareStringOrdinal(text.data(), static_cast<int>(text.size()), what.data(), static_cast<int>(what.size()), TRUE) == CSTR_EQUAL;
    };
    auto found = std::ranges::find_if(apps, [&](const App& app) { return same(app.id); });
    if (found == apps.end()) found = std::ranges::find_if(apps, [&](const App& app) { return same(app.name); });
    return found == apps.end() ? nullptr : &*found;
}

Result<> Open(std::wstring_view what) { return Do({.line = {}, .root = false, .terminal = {}, .open = std::wstring(what)}); }

Result<> OpenApart(std::wstring_view app) { return Do({.line = {}, .root = false, .terminal = {}, .open = std::wstring(app), .patient = true, .apart = true}); }

Result<> ShowInFinder(const App& app) { return Do({.line = L"open -R " + Guest::Quote(app.path), .root = false, .terminal = {}, .open = {}, .patient = true}); }

Result<> MoveToTrash(const App& app) {
    if (app.apple) return Fail(Text::Format(IDS_ERR_APP_STAYS, app.name));
    return Do(
        {.line = Guest::ScriptLine(L"osascript -l JavaScript -e", EmbeddedText(IDR_TRASH), {app.path}),
         .root = false,
         .terminal = {},
         .open = {},
         .patient = true});
}

Result<Installed> Install(const fs::path& file, const InstallHooks& hooks, std::stop_token stop) {
    const FileHandle in(CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
    LARGE_INTEGER size{};
    if (!in || !GetFileSizeEx(in.get(), &size)) return Fail(ErrorText(file.wstring(), GetLastError()));
    const auto tell = [&](Step step, double part) { if (hooks.progress) hooks.progress(step, part); };
    std::optional<std::wstring> broken;  // the file of Windows
    Installed installed;
    Guest::Dialogue dialogue;
    dialogue.input = [&](const std::function<bool(std::string_view)>& write) {
        std::string bytes(1u << 20, '\0');
        for (std::uint64_t done = 0, total = static_cast<std::uint64_t>(size.QuadPart); done < total;) {
            DWORD read = 0;
            if (!ReadFile(in.get(), bytes.data(), static_cast<DWORD>(std::min<std::uint64_t>(bytes.size(), total - done)), &read, nullptr) || !read) {
                broken = ErrorText(file.wstring(), read ? GetLastError() : ERROR_HANDLE_EOF);
                return;
            }
            if (!write(std::string_view(bytes).substr(0, read))) return;
            done += read;
            tell(Step::Sending, static_cast<double>(done) / static_cast<double>(total));
        }
    };
    dialogue.line = [&](std::string_view line) -> std::string {
        const std::string_view word = line.substr(0, line.find(' '));
        const std::wstring rest = FromUtf8(line.substr(std::min(word.size() + 1, line.size())));
        if (word == "step") tell(rest == L"check" ? Step::Checking : Step::Installing, -1);
        else if (word == "percent") tell(Step::Installing, std::wcstod(rest.c_str(), nullptr) / 100);
        else if (word == "ask") return hooks.trust && hooks.trust(rest) ? "yes\n" : "no\n";
        else if (word == "done" && !rest.empty()) installed.names.push_back(fs::path(rest).stem().wstring());
        else if (word == "open") installed.opened = true;
        return {};
    };
    const auto answer = Guest::RunInMac(
        {.line = Guest::ScriptLine(L"/bin/bash -c", EmbeddedText(IDR_INSTALL), {L"install", file.filename().wstring(), std::to_wstring(size.QuadPart)}),
         .root = true,
         .terminal = {},
         .open = {},
         .patient = true},
        dialogue, stop);
    if (broken) return Fail(*broken);
    if (!answer) return Fail(answer.error());
    if (answer->code == kNotTrusted) return Fail(Text::Get(IDS_CANCELED));
    if (answer->code) return Fail(Text::Format(IDS_ERR_APP_INSTALL, file.filename().wstring(), Reason(*answer)));
    return installed;
}

}  // namespace WM::Apps
