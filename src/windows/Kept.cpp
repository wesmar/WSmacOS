// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "windows/Kept.h"
#include "support/Common.h"
#include "support/Settings.h"
#include <cstring>
#include <fstream>

namespace WM::Windows {
namespace {

const std::wstring kPlaces = std::wstring(Settings::Key()) + L"\\Windows";
constexpr char kMark[] = "WSmacOS edges 1";
constexpr std::uint32_t kMostName = 256, kMostSide = 1024;  // what is larger was not written here

struct Head {
    std::uint32_t name, front, margin, across, down;
};

}  // namespace

std::optional<Place> ReadPlace(const std::wstring& app) {
    Place place;
    DWORD size = sizeof place;
    if (RegGetValueW(HKEY_CURRENT_USER, kPlaces.c_str(), app.c_str(), RRF_RT_REG_BINARY, nullptr, &place, &size) != ERROR_SUCCESS || size != sizeof place)
        return std::nullopt;
    return place;
}

void WritePlace(const std::wstring& app, const Place& place) {
    RegSetKeyValueW(HKEY_CURRENT_USER, kPlaces.c_str(), app.c_str(), REG_BINARY, &place, sizeof place);
}

Frames ReadFrames(const std::filesystem::path& file) {
    const std::string bytes = FileBytes(file);
    std::string_view rest = bytes;
    const auto take = [&](void* to, std::size_t size) {
        if (rest.size() < size) return false;
        std::memcpy(to, rest.data(), size);
        rest.remove_prefix(size);
        return true;
    };
    Frames frames;
    if (char mark[sizeof kMark]; !take(mark, sizeof mark) || std::memcmp(mark, kMark, sizeof mark) != 0) return frames;
    for (Head head; take(&head, sizeof head);) {
        if (!head.name || head.name > kMostName || head.margin > kMostSide || !head.across || head.across > kMostSide || !head.down || head.down > kMostSide)
            return {};
        std::wstring name(head.name, L'\0');
        auto frame = std::make_shared<Frame>();
        frame->margin = head.margin;
        frame->across = head.across;
        frame->down = head.down;
        frame->pixels.resize(std::size_t{4} * (head.margin + head.across) * (head.margin + head.down));
        if (!take(name.data(), name.size() * sizeof(wchar_t)) || !take(frame->pixels.data(), frame->pixels.size() * sizeof(std::uint32_t))) return {};
        frames[{std::move(name), head.front != 0}] = std::move(frame);
    }
    return rest.empty() ? frames : Frames{};
}

void WriteFrames(const std::filesystem::path& file, const Frames& frames) {
    std::error_code ignored;
    std::filesystem::create_directories(file.parent_path(), ignored);
    std::filesystem::path fresh = file;
    fresh += L".new";
    std::ofstream out(fresh, std::ios::binary | std::ios::trunc);
    const auto put = [&](const void* from, std::size_t size) { out.write(static_cast<const char*>(from), static_cast<std::streamsize>(size)); };
    put(kMark, sizeof kMark);
    for (const auto& [shape, frame] : frames) {
        const Head head{static_cast<std::uint32_t>(shape.first.size()), shape.second, frame->margin, frame->across, frame->down};
        put(&head, sizeof head);
        put(shape.first.data(), shape.first.size() * sizeof(wchar_t));
        put(frame->pixels.data(), frame->pixels.size() * sizeof(std::uint32_t));
    }
    out.close();
    if (out) std::filesystem::rename(fresh, file, ignored);
    else std::filesystem::remove(fresh, ignored);
}

}  // namespace WM::Windows
