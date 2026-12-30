// WSmacOS © 2026 Marek Wesołowski - wesmar
// Files of macOS for programs of Windows, from the clipboard or out of the hand of the person. Windows sees them where they
// are, when they are on the drive with the files of macOS; otherwise macOS copies them into a folder of ours.
#pragma once
#include "guest/Process.h"
#include <Windows.h>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace WM::Bridges {

class MacFiles {
public:
    struct Ways {
        std::filesystem::path room;  // where the copies come to
        std::wstring roomInMac;      // the same for macOS; empty: none can come
        std::function<std::wstring(std::wstring_view)> find;  // where Windows sees a file of macOS already; empty: nowhere
    };
    enum class Came {
        All,
        Some,
        TooMuch,
        None
    };  // Some: others could not be read; TooMuch: nothing was copied; None: macOS turned off, or nobody waits any more

    // `series`: the beginning of the names of its folders.
    MacFiles(Guest::AgentDevice& agent, Guest::SocketDevice& sockets, Ways ways, std::wstring series)
        : m_agent(agent), m_sockets(sockets), m_ways(std::move(ways)), m_series(std::move(series)) {}

    [[nodiscard]] bool possible() const noexcept { return !m_ways.roomInMac.empty(); }
    void Take(std::vector<std::wstring> files);  // these from now on
    [[nodiscard]] const std::vector<std::wstring>& files() const noexcept { return m_files; }
    void Forget() { m_files.clear(); }           // the copies stay

    [[nodiscard]] std::vector<std::wstring> InPlace() const;  // empty: not all of them are to be seen
    // Begins to copy them, into a folder of its own each time. Not `all`: only when they are few and small.
    void Copy(bool all);
    // `wait` for an event; false: no longer.
    Came Wait(const std::function<bool(HANDLE)>& wait);
    void Stop() { m_copier.reset(); }
    [[nodiscard]] std::vector<std::wstring> Copies() const;
    [[nodiscard]] std::vector<std::wstring> Awaited() const;  // where the next copies will be
    void Remove() const;  // all copies

private:
    [[nodiscard]] std::wstring Folder(std::uint64_t number) const { return m_series + std::to_wstring(number); }

    Guest::AgentDevice& m_agent;
    Guest::SocketDevice& m_sockets;
    const Ways m_ways;
    const std::wstring m_series;
    std::vector<std::wstring> m_files;
    std::optional<Guest::Process> m_copier;
    std::uint64_t m_folder = 0;  // the last one
};

// As programs of Windows give files to each other (CF_HDROP).
std::vector<std::byte> DropList(const std::vector<std::wstring>& files);

}  // namespace WM::Bridges
