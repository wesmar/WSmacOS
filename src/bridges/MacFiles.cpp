// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "bridges/MacFiles.h"
#include "guest/Commands.h"
#include "resources/resource.h"
#include "support/Text.h"
#include <ShlObj.h>
#include <algorithm>
#include <cstring>
#include <format>

namespace WM::Bridges {
namespace {

constexpr int kAtOnceKb = 256 << 10;    // files up to this come before anybody wants them
constexpr std::uint32_t kTooLarge = 3;  // clipfiles.sh
constexpr std::uint64_t kFolders = 3;   // kept: a program of Windows may still copy out of the ones before

constexpr wchar_t kAsPerson[] = LR"(u=$(stat -f %u /dev/console); [ "$u" -ge 500 ] || exit 1; exec launchctl asuser "$u" sudo -u "#$u" /bin/sh -c "$@")";

}  // namespace

void MacFiles::Take(std::vector<std::wstring> files) {
    m_copier.reset();
    m_files = std::move(files);
}

std::vector<std::wstring> MacFiles::InPlace() const {
    std::vector<std::wstring> places;
    for (const std::wstring& file : m_files) {
        std::wstring place = m_ways.find ? m_ways.find(file) : std::wstring();
        if (place.empty()) return {};
        places.push_back(std::move(place));
    }
    return places;
}

void MacFiles::Copy(bool all) {
    m_copier.reset();
    if (!possible() || m_files.empty()) return;
    std::error_code ignored;
    if (++m_folder > kFolders) std::filesystem::remove_all(m_ways.room / Folder(m_folder - kFolders), ignored);
    std::vector<std::wstring> words{
        L"/bin/sh",
        L"-c",
        kAsPerson,
        L"sh",
        FromUtf8(EmbeddedText(IDR_CLIPFILES)),
        L"clipfiles",
        std::format(L"{}/{}", m_ways.roomInMac, Folder(m_folder)),
        std::to_wstring(all ? 0 : kAtOnceKb)};
    auto process = Guest::Process::Start(
        m_agent, m_sockets, {.words = std::move(words), .environment = {L"PATH=/usr/bin:/bin:/usr/sbin:/sbin"}, .terminal = {}});
    if (!process) return;
    std::string names;
    for (const std::wstring& file : m_files) (names += ToUtf8(file)) += '\0';
    process->in().Write(names);
    process->in().Finish();
    m_copier.emplace(std::move(*process));
}

MacFiles::Came MacFiles::Wait(const std::function<bool(HANDLE)>& wait) {
    if (!m_copier) return Came::None;
    do
        if (!wait(m_copier->out().readable()) || !m_copier) return Came::None;
    while (m_copier->out().Read());
    const auto code = m_copier->ExitCode();
    m_copier.reset();
    if (!code) return Came::None;
    return *code == kTooLarge ? Came::TooMuch : *code ? Came::Some : Came::All;
}

std::vector<std::wstring> MacFiles::Copies() const {
    std::vector<std::wstring> copies;
    std::error_code ignored;
    if (m_folder)
        for (const auto& item : std::filesystem::directory_iterator(m_ways.room / Folder(m_folder), ignored)) copies.push_back(item.path().wstring());
    std::ranges::sort(copies);
    return copies;
}

std::vector<std::wstring> MacFiles::Awaited() const {
    std::vector<std::wstring> places;
    for (const std::wstring& file : m_files) places.push_back((m_ways.room / Folder(m_folder + 1) / file.substr(file.rfind(L'/') + 1)).wstring());
    return places;
}

void MacFiles::Remove() const {
    std::error_code ignored;
    for (std::uint64_t number = m_folder > kFolders ? m_folder - kFolders : 0; number < m_folder;)
        std::filesystem::remove_all(m_ways.room / Folder(++number), ignored);
}

std::vector<std::byte> DropList(const std::vector<std::wstring>& files) {
    std::wstring names;
    for (const std::wstring& file : files) {
        names += file;
        names += L'\0';
    }
    names += L'\0';
    const DROPFILES head{.pFiles = sizeof head, .fWide = TRUE};
    std::vector<std::byte> list(sizeof head + names.size() * sizeof(wchar_t));
    std::memcpy(list.data(), &head, sizeof head);
    std::memcpy(list.data() + sizeof head, names.data(), names.size() * sizeof(wchar_t));
    return list;
}

}  // namespace WM::Bridges
