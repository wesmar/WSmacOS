// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "share/FolderDevice.h"
#include "support/Text.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <format>
#include <ranges>

namespace WM::Share {
namespace {

constexpr UINT16 kKind = 26, kQueues = 2;  // one for urgent requests, one for the others; Apple's driver puts all into the first
constexpr std::size_t kWorkers = 4;

struct Settings {
    char tag[36];
    UINT32 queues;
};
constexpr Settings kSettings{"com.apple.virtio-fs.automount", kQueues - 1};

constexpr Pci::Identity kIdentity = Virtio::Identity(kKind, 0x01, 0x80, 0x06);  // class: storage, other

// The real place of a folder, through all links: \\?\C:\..., or \\?\UNC\server\...
struct Real {
    std::wstring path, name;
};

Result<Real> RealPath(const std::wstring& path) {
    const FileHandle folder(CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr));
    if (!folder) return Fail(ErrorText(path, GetLastError()));
    std::wstring real(32768, L'\0');
    const DWORD length = GetFinalPathNameByHandleW(folder.get(), real.data(), static_cast<DWORD>(real.size()), FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (!length || length >= real.size()) return Fail(ErrorText(path, GetLastError()));
    real.resize(length);
    FILE_BASIC_INFO info{};
    if (!GetFileInformationByHandleEx(folder.get(), FileBasicInfo, &info, sizeof info) || !(info.FileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return Fail(ErrorText(path, ERROR_DIRECTORY));
    const auto closed = [](std::wstring text) {
        if (text.ends_with(L'\\')) text.pop_back();
        return text;
    };
    real = closed(real);
    std::wstring name = real.substr(real.find_last_of(L'\\') + 1);
    if (name.ends_with(L':')) name.pop_back();  // a whole drive
    if (const DWORD attributes = GetFileAttributesW(real.c_str()); attributes != INVALID_FILE_ATTRIBUTES && attributes & FILE_ATTRIBUTE_REPARSE_POINT) {
        // Another drive that is mounted in a directory: its own name leads to it without a link on the way.
        std::wstring volume(MAX_PATH, L'\0');
        const DWORD size = GetFinalPathNameByHandleW(folder.get(), volume.data(), static_cast<DWORD>(volume.size()), FILE_NAME_NORMALIZED | VOLUME_NAME_GUID);
        if (size && size < volume.size()) real = closed(volume.substr(0, size));
    }
    return Real{std::move(real), std::move(name)};
}

}  // namespace

FolderDevice::FolderDevice() : VirtioDevice(kIdentity, kQueues) {}

FolderDevice::~FolderDevice() {
    if (m_end) SetEvent(m_end.get());
}

std::vector<Folder> FolderDevice::Named(const std::vector<Wanted>& folders, const LogFn& log) const {
    std::vector<Folder> named;
    for (const Wanted& wanted : folders) {
        auto real = RealPath(wanted.path);
        if (!real) {
            if (log) log(real.error());
            continue;
        }
        const auto old = std::ranges::find(m_folders, real->path, &Folder::path);
        const std::string name = old == m_folders.end() ? ToUtf8(real->name) : old->name;
        const auto taken = [&](const std::string& one) {
            const auto has = [&](const Folder& folder) { return folder.path != real->path && _stricmp(folder.name.c_str(), one.c_str()) == 0; };
            return std::ranges::any_of(named, has) || std::ranges::any_of(m_folders, has);
        };
        std::string text = name;
        for (int i = 2; taken(text); ++i) text = std::format("{} {}", name, i);
        named.push_back({std::move(real->path), std::move(text), wanted.readOnly});
    }
    return named;
}

void FolderDevice::Change(const std::vector<Wanted>& folders, const LogFn& log) {
    auto named = Named(folders, log);
    std::shared_ptr<FolderServer> server;
    {
        const auto guard = work();
        m_folders = named;
        server = m_server;
    }
    if (server) server->Change(named);
}

Result<> FolderDevice::Open(const std::vector<Wanted>& folders, const LogFn& log) {
    m_folders = Named(folders, log);
    m_server = std::make_shared<FolderServer>(m_folders);
    m_end.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    m_asked.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    if (!m_end || !m_asked) return Fail(ErrorText(Text::Get(IDS_ERR_DEVICE), GetLastError()));
    for (std::size_t i = 0; i < kWorkers; ++i) m_workers.emplace_back([this] { Work(); });
    return {};
}

UINT32 FolderDevice::ReadSettings(UINT64 offset) {
    static constexpr auto kWords = std::bit_cast<std::array<UINT32, sizeof(Settings) / sizeof(UINT32)>>(kSettings);
    return offset / 4 < kWords.size() ? kWords[static_cast<std::size_t>(offset / 4)] : 0;
}

void FolderDevice::Dropped() {
    // Requests still being answered keep the server they began with, and are given back to nobody.
    if (m_server) m_server = std::make_shared<FolderServer>(m_folders);
}

void FolderDevice::Work() {
    SetThreadDescription(GetCurrentThread(), L"WSmacOS folders");
    constexpr std::size_t kRoom = FolderServer::kMostRequest;
    const auto room = std::make_unique_for_overwrite<BYTE[]>(2 * kRoom);
    const HANDLE events[]{m_end.get(), m_asked.get()};
    while (WaitForMultipleObjects(static_cast<DWORD>(std::size(events)), events, FALSE, INFINITE) == WAIT_OBJECT_0 + 1)
        while (AnswerOne({room.get(), kRoom}, {room.get() + kRoom, kRoom})) {}
}

bool FolderDevice::AnswerOne(std::span<BYTE> request, std::span<BYTE> answer) {
    std::optional<Virtio::Chain> chain;
    std::shared_ptr<FolderServer> server;
    std::shared_ptr<void> closing;  // goes last, without the lock
    UINT16 from = 0;
    UINT32 size = 0;
    {
        const auto guard = work();
        if (!running()) return false;
        for (; from < kQueues; ++from) {
            chain = queue(from).Take(memory());
            if (chain) break;
            if (queue(from).broken()) Announce(from);
        }
        if (!chain) return false;
        server = m_server;
        size = static_cast<UINT32>(std::min<UINT64>(Virtio::Length(chain->request), request.size()));
        if (!Virtio::Read(memory(), chain->request, 0, request.data(), size)) size = 0;
        for (UINT16 i = 0; i < kQueues; ++i)
            if (queue(i).Waits(memory())) {  // for another worker
                SetEvent(m_asked.get());
                break;
            }
    }
    const std::size_t room = static_cast<std::size_t>(std::min<UINT64>(Virtio::Length(chain->answer), answer.size()));
    UINT32 length = server->Answer(request.first(size), answer.first(room), closing);

    const auto guard = work();
    if (server != m_server) return true;  // macOS started anew meanwhile
    if (length && !Virtio::Write(memory(), chain->answer, 0, answer.data(), length)) length = 0;
    queue(from).Give(memory(), *chain, length);
    Announce(from);
    return true;
}

}  // namespace WM::Share
