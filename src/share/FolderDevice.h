// WSmacOS © 2026 Marek Wesołowski - wesmar
// The folders of Windows inside macOS: a virtio file system device (virtio 1.2, 5.11). The driver is
// Apple's own, AppleVirtIOFS; with this tag macOS mounts it by itself, as /Volumes/My Shared Files.
#pragma once
#include "share/FolderServer.h"
#include "support/Common.h"
#include "virtio/VirtioDevice.h"
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace WM::Share {

// A folder as the user names it. Its name in macOS is that of the folder, with a number where it is taken.
struct Wanted {
    std::wstring path;
    bool readOnly = false;
    bool operator==(const Wanted&) const = default;
};

class FolderDevice final : public Virtio::VirtioDevice {
public:
    FolderDevice();
    ~FolderDevice() override;

    // A folder that is not there now, as one of the network may be, is told to `log` and left out.
    Result<> Open(const std::vector<Wanted>& folders, const LogFn& log);
    // While macOS runs.
    void Change(const std::vector<Wanted>& folders, const LogFn& log);

    // Single files and folders of Windows for macOS to read, where they are; nothing else in their folders is told. The answer is
    // their paths in macOS, without those that are not there. They are not listed beside the shared folders, and go when some
    // more have been offered: macOS may still copy the ones before.
    std::vector<std::wstring> Offer(const std::vector<std::wstring>& files, const LogFn& log);
    // A folder of Windows that macOS may write into, not listed either; its path in macOS. Before Open.
    std::wstring Lend(const std::filesystem::path& folder);

private:
    UINT32 ReadSettings(UINT64 offset) override;
    HANDLE Bell(UINT16) const override { return m_asked.get(); }
    void Dropped() override;

    void Work();
    bool AnswerOne(std::span<BYTE> request, std::span<BYTE> answer);

    // Its names are those that the folders have already, or new ones.
    [[nodiscard]] std::vector<Folder> Named(const std::vector<Wanted>& folders, const LogFn& log) const;

    void Set(std::vector<Folder> folders);  // with m_changing

    std::mutex m_changing;                    // held by who changes the three below
    std::vector<Folder> m_folders;            // the shared ones, then the others; changed with the lock of work()
    std::deque<std::vector<Folder>> m_offers;  // the last one is the newest
    std::vector<Folder> m_lent;
    std::uint64_t m_offered = 0;
    KernelHandle m_end, m_asked;
    std::shared_ptr<FolderServer> m_server;  // of this start of macOS; changed with the lock of work()
    std::vector<std::jthread> m_workers;
};

}  // namespace WM::Share
