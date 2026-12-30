// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "share/FolderServer.h"
#include "share/Names.h"
#include "support/Common.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <format>
#include <limits>
#include <new>
#include <ranges>

namespace WM::Share {
namespace {

using namespace std::string_view_literals;
using std::unexpected;

// Seconds macOS may keep what it was told: so late it sees a change made in Windows. Apple's driver knows nothing
// shorter. With our kext it does not matter, that one asks by itself whenever something is looked at.
constexpr UINT64 kValid = 1, kValidWatched = 1u << 30;
constexpr UINT32 kBlock = 4096, kLongestName = 255, kLongestAttribute = 64 * 1024;
constexpr UINT32 kPermissions = 01777, kWritable = 0222;
constexpr int kDeepest = 1024;
// The number of ENOTSUP in macOS itself, its driver passes it on: the system then keeps extended attributes in a file "._name" of their own.
// In the number of changes, for the kext:
constexpr UINT32 kNumbered = 1u << 31;   // the file may be known by its number
constexpr UINT32 kElsewhere = 1u << 30;  // the name it was known by is not its name any more
constexpr UINT32 kReused = 1u << 29;     // once it is removed, another file may get the number
constexpr UINT32 kChanges = kReused - 1;
constexpr std::wstring_view kFromInternet = L"Zone.Identifier";  // of Windows, means nothing to macOS

constexpr UINT64 kEpoch = 116'444'736'000'000'000, kSecond = 10'000'000;  // FILETIME: 1970, one second

void SetTime(UINT64 time, UINT64& seconds, UINT32& nanoseconds) {
    time = time > kEpoch ? time - kEpoch : 0;
    seconds = time / kSecond;
    nanoseconds = static_cast<UINT32>(time % kSecond * 100);
}

LARGE_INTEGER ToFileTime(UINT64 seconds, UINT32 nanoseconds) {
    constexpr UINT64 kLast = (static_cast<UINT64>(std::numeric_limits<LONGLONG>::max()) - kEpoch) / kSecond - 1;
    const auto signedSeconds = static_cast<INT64>(seconds);
    const UINT64 since = signedSeconds < 0 ? 0 : std::min(seconds, kLast);
    return {.QuadPart = static_cast<LONGLONG>(kEpoch + since * kSecond + std::min(nanoseconds, 999'999'999u) / 100)};
}

LARGE_INTEGER Now() {
    FILETIME now{};
    GetSystemTimePreciseAsFileTime(&now);
    return {.QuadPart = static_cast<LONGLONG>(static_cast<UINT64>(now.dwHighDateTime) << 32 | now.dwLowDateTime)};
}

UINT32 TypeOf(DWORD attributes, DWORD tag) {
    if (IsLink(attributes, tag)) return Fuse::kLinkType;
    return attributes & FILE_ATTRIBUTE_DIRECTORY ? Fuse::kDirectoryType : Fuse::kFileType;
}

OVERLAPPED At(UINT64 offset) {
    OVERLAPPED place{};
    place.Offset = static_cast<DWORD>(offset);
    place.OffsetHigh = static_cast<DWORD>(offset >> 32);
    return place;
}

// A file system that has no numbers for its files gets one made of the path.
UINT64 IdOf(const FileFacts& facts, const std::wstring& path) {
    return facts.id ? facts.id : std::hash<std::wstring>{}(path) | 1ull << 63;
}

std::wstring StreamPath(const std::wstring& path, const std::wstring& name) { return path + L':' + name + L":$DATA"; }

// A shared folder itself. Without the \ at the end, that of a whole drive would be the device, not its first directory.
std::wstring TopOf(const std::wstring& folder) {
    return folder.ends_with(L':') || (folder.ends_with(L'}') && folder.rfind(L'\\') == 3) ? folder + L'\\' : folder;
}

}  // namespace

template <class T>
bool FolderServer::Call::Take(T& value) {
    if (in.size() < sizeof value) return false;
    std::memcpy(&value, in.data(), sizeof value);
    in = in.subspan(sizeof value);
    return true;
}

std::optional<std::string_view> FolderServer::Call::TakeText() {
    const std::string_view rest(reinterpret_cast<const char*>(in.data()), in.size());
    const std::size_t end = rest.find('\0');
    if (end == rest.npos) return std::nullopt;
    in = in.subspan(end + 1);
    return rest.substr(0, end);
}

template <class T>
FolderServer::Answered FolderServer::Give(Call& call, const T& value, UINT32 at) {
    if (call.out.size() < at + sizeof value) return unexpected(Fuse::kInvalid);
    std::memcpy(call.out.data() + at, &value, sizeof value);
    return static_cast<UINT32>(at + sizeof value);
}

unexpected<int> FolderServer::Windows() { return unexpected(ToGuestError(GetLastError())); }

FolderServer::FolderServer(std::vector<Folder> folders) { Change(folders); }

bool FolderServer::Told(const Folder& folder, const std::wstring& name) {
    return folder.only.empty() || std::ranges::any_of(folder.only, [&](const std::wstring& one) {
               return CompareStringOrdinal(one.c_str(), -1, name.c_str(), -1, TRUE) == CSTR_EQUAL;
           });
}

void FolderServer::Add(const Folder& folder) {
    DWORD serial = 0, can = 0;
    if (const FileHandle handle = OpenFileAt(TopOf(folder.path), FILE_READ_ATTRIBUTES))
        GetVolumeInformationByHandleW(handle.get(), nullptr, 0, &serial, nullptr, &can, nullptr, 0);
    const bool here = !folder.path.starts_with(LR"(\\?\UNC\)");
    // macOS knows a file again by its number. What was offered twice has to be two folders for it: each shows other files.
    const UINT64 own = folder.unlisted ? UINT64{m_folders.size() + 1} << 32 : 0;
    m_disks.push_back(
        {.mixed = (serial + own) * 0x9E37'79B9'7F4A'7C15ull,
         .lasting = here && can & FILE_SUPPORTS_OPEN_BY_FILE_ID,
         .leaving = (can & FILE_SUPPORTS_POSIX_UNLINK_RENAME) != 0,
         .modes = here && can & FILE_SUPPORTS_EXTENDED_ATTRIBUTES,
         .streams = (can & FILE_NAMED_STREAMS) != 0});
    m_folders.push_back(folder);
}

void FolderServer::Change(const std::vector<Folder>& folders) {
    std::vector<std::shared_ptr<File>> closed;  // let go last, without a lock
    const std::unique_lock alone(m_handles);
    m_changed = static_cast<UINT64>(Now().QuadPart);
    const auto same = [](const Folder& one, const Folder& other) {
        return CompareStringOrdinal(one.path.c_str(), -1, other.path.c_str(), -1, TRUE) == CSTR_EQUAL && one.unlisted == other.unlisted &&
               (!one.unlisted || one.name == other.name);
    };
    for (Folder& old : m_folders) {
        const auto now = std::ranges::find_if(folders, [&](const Folder& folder) { return same(folder, old); });
        if (now == folders.end()) old.ended = true;
        else old = *now;
    }
    for (const Folder& folder : folders)
        if (std::ranges::none_of(m_folders, [&](const Folder& old) { return same(folder, old); })) Add(folder);

    const std::scoped_lock guard(m_lock);
    std::erase_if(m_files, [&](auto& entry) {
        std::shared_ptr<File>& file = entry.second;
        if (file->node == Fuse::kRoot || !m_folders[file->folder].ended) return false;
        if (const auto node = m_nodes.find(file->node); node != m_nodes.end()) {
            std::erase(node->second.open, entry.first);
            Last(node->second, *file);
        }
        closed.push_back(std::move(file));
        return true;
    });
}

UINT32 FolderServer::Answer(std::span<const BYTE> request, std::span<BYTE> answer, std::shared_ptr<void>& closing) {
    Fuse::RequestHeader header{};
    if (request.size() < sizeof header) return 0;
    std::memcpy(&header, request.data(), sizeof header);
    if (header.request == Fuse::kForget) {
        Fuse::ForgetRequest forget{};
        std::memcpy(&forget, request.data() + sizeof header, std::min(sizeof forget, request.size() - sizeof header));
        Forget(header.node, forget.lookups);
        return 0;
    }
    if (answer.size() < sizeof(Fuse::AnswerHeader)) return 0;

    Answered answered = unexpected(Fuse::kInvalid);
    if (header.length >= sizeof header && header.length <= request.size()) {
        Call call{header, request.subspan(sizeof header, header.length - sizeof header), answer.subspan(sizeof(Fuse::AnswerHeader)), closing};
        try {
            answered = Dispatch(call);
        } catch (const std::bad_alloc&) {
            answered = unexpected(Fuse::kNoMemory);
        }
    }
    const Fuse::AnswerHeader back{
        .length = static_cast<UINT32>(sizeof back) + answered.value_or(0), .error = answered ? 0 : -answered.error(), .unique = header.unique};
    std::memcpy(answer.data(), &back, sizeof back);
    return back.length;
}

FolderServer::Answered FolderServer::Dispatch(Call& call) {
    if (call.header.request == Fuse::kRename || call.header.request == Fuse::kRename2) return Move(call);
    const std::shared_lock handles(m_handles);
    switch (call.header.request) {
    case Fuse::kInit: return Init(call);
    case Fuse::kLookup: return Lookup(call);
    case Fuse::kGetAttributes: return GetAttributes(call);
    case Fuse::kSetAttributes: return SetAttributes(call);
    case Fuse::kOpen: return Open(call, false);
    case Fuse::kOpenDirectory: return Open(call, true);
    case Fuse::kCreate: return Create(call);
    case Fuse::kMakeDirectory: return Make(call);
    case Fuse::kSymlink: return Symlink(call);
    case Fuse::kReadLink: return ReadLinkOf(call);
    case Fuse::kUnlink: return Unlink(call, false);
    case Fuse::kRemoveDirectory: return Unlink(call, true);
    case Fuse::kLink: return Link(call);
    case Fuse::kRead: return Read(call);
    case Fuse::kWrite: return Write(call);
    case Fuse::kReadDirectory: return ReadDirectory(call);
    case Fuse::kSync: return Sync(call);
    case Fuse::kSeek: return Seek(call);
    case Fuse::kRelease: case Fuse::kReleaseDirectory: return Release(call);
    case Fuse::kStatistics: return Statistics(call);
    case Fuse::kGetExtended: return GetExtended(call);
    case Fuse::kSetExtended: return SetExtended(call);
    case Fuse::kListExtended: return ListExtended(call);
    case Fuse::kRemoveExtended: return RemoveExtended(call);
    case Fuse::kForgetMany: return ForgetMany(call);
    case Fuse::kFlush: case Fuse::kSyncDirectory: case Fuse::kDestroy: return 0u;
    default: return unexpected(Fuse::kNoFunction);
    }
}

// ---- The files the guest knows ----

UINT64 FolderServer::NumberOf(std::size_t folder, UINT64 id) const {
    const UINT64 number = id ^ m_disks[folder].mixed;
    return number > Fuse::kRoot ? number : ~number;
}

FolderServer::Placed FolderServer::Locate(UINT64 node, bool write) {
    if (node == Fuse::kRoot) return unexpected(write ? Fuse::kAccess : Fuse::kInvalid);
    Place place;
    const std::scoped_lock guard(m_lock);
    std::vector<const std::wstring*> names;
    for (UINT64 at = node;;) {
        const auto found = m_nodes.find(at);
        if (found == m_nodes.end()) return unexpected(Fuse::kStale);
        const Node& one = found->second;
        if (at == node) place = {.path = {}, .name = one.name, .folder = one.key.folder, .id = one.key.id};
        if (one.gone) return unexpected(Fuse::kNoEntry);
        if (one.name.empty()) {
            place.folder = one.key.folder;
            break;
        }
        names.push_back(&one.name);
        if (names.size() > kDeepest) return unexpected(Fuse::kLoop);
        at = one.parent;
    }
    const Folder& folder = m_folders[place.folder];
    if (folder.ended) return unexpected(Fuse::kNoEntry);
    if (write && folder.readOnly) return unexpected(Fuse::kReadOnly);
    place.path = names.empty() ? TopOf(folder.path) : folder.path;
    for (const std::wstring* name : std::views::reverse(names)) (place.path += L'\\') += *name;
    return place;
}

FolderServer::Placed FolderServer::Child(UINT64 directory, std::string_view name, bool write) {
    Placed place = Locate(directory, write);
    if (!place) return place;
    {
        const std::scoped_lock guard(m_lock);
        const auto found = m_nodes.find(directory);
        if (found == m_nodes.end() || !found->second.directory) return unexpected(Fuse::kNotDirectory);
    }
    if (write && (name == "." || name == "..")) return unexpected(Fuse::kExists);
    const auto given = ToWindows(name);
    if (!given) return unexpected(name.contains('/') || name.empty() || name.front() == '.' ? Fuse::kInvalid : Fuse::kBadText);
    std::wstring whole = Compose(*given);
    if (given->size() > kLongestName && whole.size() > kLongestName) return unexpected(Fuse::kNameTooLong);
    place->path += L'\\';
    // Files made on Windows have the accents inside of the letters, a file made in another way is found as well.
    if (whole != *given && !Examine(place->path + whole) && Examine(place->path + *given)) whole = *given;
    if (place->name.empty() && !Told(m_folders[place->folder], whole)) return unexpected(Fuse::kNoEntry);
    place->path += whole;
    place->name = std::move(whole);
    place->id = 0;
    return place;
}

std::shared_ptr<FolderServer::File> FolderServer::FindFile(UINT64 number) {
    const std::scoped_lock guard(m_lock);
    const auto found = m_files.find(number);
    return found == m_files.end() ? nullptr : found->second;
}

UINT64 FolderServer::AddFile(FileHandle handle, UINT64 node, const Place& place, DWORD access, DWORD flags) {
    const auto file = std::make_shared<File>();
    file->handle = std::move(handle);
    file->node = node;
    file->folder = place.folder;
    file->top = place.name.empty();
    file->access = access;
    file->flags = flags;
    file->write = (access & (GENERIC_READ | GENERIC_WRITE)) == (GENERIC_READ | GENERIC_WRITE);
    const std::scoped_lock guard(m_lock);
    const UINT64 number = m_nextFile++;
    m_files.emplace(number, file);
    if (const auto found = m_nodes.find(node); found != m_nodes.end()) found->second.open.push_back(number);
    return number;
}

std::optional<UINT64> FolderServer::OpenAgain(UINT64 node, const Place& place, bool write) {
    std::shared_ptr<File> same;
    {
        const std::scoped_lock guard(m_lock);
        const auto found = m_nodes.find(node);
        if (found == m_nodes.end()) return std::nullopt;
        for (const UINT64 number : found->second.open)
            if (const auto file = m_files.find(number); file != m_files.end() && file->second->handle && file->second->write) same = file->second;
    }
    if (!same) return std::nullopt;
    const auto facts = Examine(place.path);  // the name may be another file's by now, and the permission gone
    if (!facts || facts->directory() || IdOf(*facts, place.path) != place.id || (write && facts->attributes & FILE_ATTRIBUTE_READONLY)) return std::nullopt;
    const std::scoped_lock guard(m_lock);
    const auto found = m_nodes.find(node);
    if (found == m_nodes.end()) return std::nullopt;
    const UINT64 number = m_nextFile++;
    m_files.emplace(number, std::move(same));
    found->second.open.push_back(number);
    return number;
}

FolderServer::Answered FolderServer::GiveEntry(Call& call, UINT64 parent, const Place& place, const FileFacts& facts, UINT32 at) {
    Fuse::Entry entry{
        .node = 0,
        .generation = 0,
        .entryValid = Valid(),
        .attributesValid = Valid(),
        .entryValidNs = 0,
        .attributesValidNs = 0,
        .attributes = Describe(call.header, place, facts, 0)};
    if (call.out.size() < at + sizeof entry) return unexpected(Fuse::kInvalid);
    const Key key{place.folder, IdOf(facts, place.path)};
    {
        const std::scoped_lock guard(m_lock);
        auto [known, added] = m_numbers.try_emplace(key, m_nextNode);
        if (!added && !m_disks[place.folder].lasting && m_nodes.at(known->second).gone) {  // the number of a removed file
            known->second = m_nextNode;
            added = true;
        }
        entry.node = known->second;
        if (added) {
            ++m_nextNode;
            m_nodes.emplace(entry.node, Node{.parent = parent, .name = place.name, .key = key});
            if (const auto above = m_nodes.find(parent); above != m_nodes.end()) ++above->second.children;
        }
        Node& node = m_nodes.at(entry.node);
        node.directory = facts.directory();
        ++node.lookups;
    }
    Moved(place.folder, key.id, parent, place.name);
    entry.attributes.device |= ChangesOf(entry.node, facts) & kChanges;
    return Give(call, entry, at);
}

void FolderServer::Moved(std::size_t folder, UINT64 id, UINT64 parent, const std::wstring& name) {
    const std::scoped_lock guard(m_lock);
    const auto known = m_numbers.find({folder, id});
    if (known == m_numbers.end()) return;
    Node& node = m_nodes.at(known->second);
    node.gone = false;
    node.name = name;
    if (node.parent == parent) return;
    const UINT64 before = std::exchange(node.parent, parent);
    if (const auto above = m_nodes.find(parent); above != m_nodes.end()) ++above->second.children;
    if (const auto above = m_nodes.find(before); above != m_nodes.end()) {
        --above->second.children;
        Prune(before);
    }
}

void FolderServer::Gone(std::size_t folder, UINT64 id, UINT64 parent, const std::wstring& name) {
    const std::scoped_lock guard(m_lock);
    const auto known = m_numbers.find({folder, id});
    if (known == m_numbers.end()) return;
    Node& node = m_nodes.at(known->second);
    // A file with several names is only gone from this one.
    if (node.parent == parent && CompareStringOrdinal(node.name.c_str(), -1, name.c_str(), -1, TRUE) == CSTR_EQUAL) node.gone = true;
}

void FolderServer::Renumber(std::size_t folder, UINT64 id, UINT64 now) {
    const std::scoped_lock guard(m_lock);
    const auto known = m_numbers.extract(Key{folder, id});
    if (!known) return;
    m_nodes.at(known.mapped()).key.id = now;
    m_numbers.insert_or_assign({folder, now}, known.mapped());
}

void FolderServer::Prune(UINT64 number) {
    for (auto found = m_nodes.find(number); found != m_nodes.end() && !found->second.lookups && !found->second.children;) {
        const UINT64 parent = found->second.parent;
        if (const auto known = m_numbers.find(found->second.key); known != m_numbers.end() && known->second == number) m_numbers.erase(known);
        m_nodes.erase(found);
        number = parent;
        found = m_nodes.find(parent);
        if (found != m_nodes.end()) --found->second.children;
    }
}

void FolderServer::Forget(UINT64 number, UINT64 lookups) {
    // Apple's driver does not close every file that it opened to read the pages of a mapping. None of them is of use
    // to anybody once the node is forgotten. They are closed after the lock is let go.
    std::vector<std::shared_ptr<File>> left;
    const std::scoped_lock guard(m_lock);
    const auto found = m_nodes.find(number);
    if (found == m_nodes.end()) return;
    Node& node = found->second;
    node.lookups -= std::min(lookups, node.lookups);
    if (node.lookups) return;
    for (const UINT64 open : std::exchange(node.open, {}))
        if (auto file = m_files.extract(open)) left.push_back(std::move(file.mapped()));
    if (!left.empty()) Last(node, *left.back());
    Prune(number);
}

FolderServer::Answered FolderServer::ForgetMany(Call& call) {
    Fuse::ForgetManyRequest many{};
    if (!call.Take(many)) return unexpected(Fuse::kInvalid);
    for (Fuse::ForgetOne one{}; many.count && call.Take(one); --many.count) Forget(one.node, one.lookups);
    return 0u;
}

void FolderServer::Last(Node& node, File& file) {
    if (node.open.empty()) file.aside = std::move(node.aside);
}

std::vector<std::shared_ptr<FolderServer::Aside>> FolderServer::Asides() {
    std::vector<std::shared_ptr<Aside>> there;
    std::erase_if(m_asides, [&](const std::weak_ptr<Aside>& one) {
        auto aside = one.lock();
        if (aside) there.push_back(std::move(aside));
        return one.expired();
    });
    return there;
}

bool FolderServer::SetAside(const Place& place, const FileFacts& facts) {
    if (m_disks[place.folder].leaving || facts.directory()) return false;
    const Key key{place.folder, IdOf(facts, place.path)};
    const auto open = [&]() -> Node* {
        const auto known = m_numbers.find(key);
        return known == m_numbers.end() || m_nodes.at(known->second).open.empty() ? nullptr : &m_nodes.at(known->second);
    };
    UINT64 next = 0;
    {
        const std::scoped_lock guard(m_lock);
        if (!open()) return false;
        next = m_nextFile++;
    }
    std::wstring path = std::format(L"{}.{:x}{:x}~", place.path, GetTickCount64(), next);
    if (!MoveFileExW(place.path.c_str(), path.c_str(), 0)) return false;
    const auto aside = std::make_shared<Aside>(std::move(path));  // goes at once if it was closed just now
    const std::scoped_lock guard(m_lock);
    m_asides.push_back(aside);
    if (Node* const node = open()) node->aside = aside;
    return true;
}

void FolderServer::PutBack(const Place& place, const FileFacts& facts) {
    const std::scoped_lock guard(m_lock);
    const auto known = m_numbers.find({place.folder, IdOf(facts, place.path)});
    if (known == m_numbers.end()) return;
    const auto aside = std::move(m_nodes.at(known->second).aside);
    if (aside && MoveFileExW(aside->path.c_str(), place.path.c_str(), 0)) aside->path.clear();
}

bool FolderServer::LiftAsides(const std::wstring& directory) {
    const std::scoped_lock guard(m_lock);
    bool lifted = false;
    for (const auto& aside : Asides()) {
        const std::size_t name = aside->path.rfind(L'\\');
        if (aside->path.compare(0, name, directory) != 0) continue;
        std::wstring above = directory.substr(0, directory.rfind(L'\\')) + aside->path.substr(name);
        if (!MoveFileExW(aside->path.c_str(), above.c_str(), 0)) continue;
        aside->path = std::move(above);
        lifted = true;
    }
    return lifted;
}

FileHandle FolderServer::OpenLike(const File& file, const std::wstring& path) {
    FileHandle handle = OpenFileAt(path, file.access, OPEN_EXISTING, file.flags);
    if (handle || GetLastError() != ERROR_ACCESS_DENIED) return handle;
    // Made read-only after it was opened: who has it open may go on.
    const DWORD attributes = GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_READONLY) ||
        !SetFileAttributesW(path.c_str(), attributes & ~FILE_ATTRIBUTE_READONLY))
        return handle;
    handle = OpenFileAt(path, file.access, OPEN_EXISTING, file.flags);
    SetFileAttributesW(path.c_str(), attributes);
    return handle;
}

std::vector<FolderServer::Held> FolderServer::LetGo(const Place& directory, const FileFacts& top) {
    // Closed already for the guest.
    for (UINT32 closing; (closing = m_closing) != 0;) m_closing.wait(closing);

    struct Below {
        UINT64 node, id;
        Held file;
    };
    std::vector<Below> below;
    {
        const std::scoped_lock guard(m_lock);
        const auto known = m_numbers.find({directory.folder, IdOf(top, directory.path)});
        if (known == m_numbers.end()) return {};
        const auto isBelow = [&](UINT64 at) {
            for (std::size_t deep = 0; deep < kDeepest; ++deep) {
                if (at == known->second) return true;
                const auto node = m_nodes.find(at);
                if (node == m_nodes.end() || node->second.parent == at) return false;
                at = node->second.parent;
            }
            return false;
        };
        for (const auto& [number, node] : m_nodes) {
            if (node.open.empty() || (node.gone && !node.aside) || !isBelow(number)) continue;
            std::vector<const File*> seen;
            for (const UINT64 open : node.open)
                if (const auto file = m_files.find(open); file != m_files.end() && file->second->handle && !std::ranges::contains(seen, file->second.get())) {
                    seen.push_back(file->second.get());
                    below.push_back({number, node.key.id, {file->second, node.aside ? node.aside->path : std::wstring{}}});
                }
        }
    }
    std::vector<Held> held;
    for (auto& [node, id, one] : below) {
        if (one.path.empty()) {
            const Placed place = Locate(node);
            if (!place) continue;
            one.path = place->path;
        }
        // Only what can be opened again, and is still the same file.
        const FileHandle again = OpenLike(*one.file, one.path);
        if (const auto facts = again ? Examine(again.get()) : std::nullopt; facts && IdOf(*facts, one.path) == id) held.push_back(std::move(one));
    }
    for (const Held& one : held) one.file->handle.reset();
    return held;
}

void FolderServer::TakeBack(const std::vector<Held>& held) {
    for (const Held& one : held) one.file->handle = OpenLike(*one.file, one.path);
}

void FolderServer::Reset() {
    std::vector<std::shared_ptr<Aside>> asides;  // let go after the files
    std::unordered_map<UINT64, std::shared_ptr<File>> files;
    const std::scoped_lock guard(m_lock);
    files.swap(m_files);
    asides = Asides();
    m_nodes.clear();
    m_numbers.clear();
}

FolderServer::~FolderServer() { Reset(); }

std::expected<FolderServer::Found, int> FolderServer::FactsOf(UINT64 node, const Placed& place) {
    int error = place ? Fuse::kNoEntry : place.error();
    if (place) {
        if (const auto facts = Examine(place->path)) {
            if (IdOf(*facts, place->path) == place->id) return Found{.facts = *facts, .place = *place};
        } else {
            error = ToGuestError(GetLastError());
        }
    }
    std::vector<UINT64> open;
    Place known;
    {
        const std::scoped_lock guard(m_lock);
        if (const auto found = m_nodes.find(node); found != m_nodes.end()) {
            open = found->second.open;
            known.folder = found->second.key.folder;
            known.id = found->second.key.id;
            if (found->second.aside) known.path = found->second.aside->path;
        }
    }
    // By its name if it has one: for WSL, an open file is still the one that has its first name now.
    if (!known.path.empty())
        if (const auto facts = Examine(known.path); facts && IdOf(*facts, known.path) == known.id)
            return Found{.facts = *facts, .place = std::move(known), .named = false};
    for (const UINT64 number : open)
        if (const auto file = FindFile(number); file && file->handle)
            if (const auto facts = Examine(file->handle.get())) return Found{.facts = *facts, .place = std::move(known), .named = false};
    return unexpected(error);
}

std::shared_ptr<FolderServer::File> FolderServer::Changeable(UINT64 node, const Placed& place, DWORD access) {
    if (place) {
        FileHandle handle = OpenFileAt(place->path, access | FILE_READ_ATTRIBUTES | FILE_READ_EA, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT);
        if (handle) {
            const auto file = std::make_shared<File>();
            file->handle = std::move(handle);
            file->folder = place->folder;
            return file;
        }
    }
    const DWORD error = GetLastError();
    std::vector<UINT64> open;
    {
        const std::scoped_lock guard(m_lock);
        if (const auto found = m_nodes.find(node); found != m_nodes.end() && found->second.gone) open = found->second.open;
    }
    for (const UINT64 number : open)
        if (auto file = FindFile(number); file && file->handle) return file;
    SetLastError(place ? error : ERROR_FILE_NOT_FOUND);
    return nullptr;
}

// ---- What a file is ----

UINT32 FolderServer::ChangesOf(UINT64 number, const FileFacts& facts) {
    if (facts.directory() || facts.link()) return 0;
    const std::scoped_lock guard(m_lock);
    const auto found = m_nodes.find(number);
    if (found == m_nodes.end()) return 0;
    Node& node = found->second;
    if (node.modified != facts.modified || node.size != facts.size) {
        if (node.modified && !node.written) ++node.changes;
        node.modified = facts.modified;
        node.size = facts.size;
    }
    node.written = StillWritten(node);
    return node.changes;
}

// The time of a file may still move until the last one who wrote has closed it.
bool FolderServer::StillWritten(const Node& node) const {
    return std::ranges::any_of(node.open, [&](UINT64 open) {
        const auto file = m_files.find(open);
        return file != m_files.end() && file->second->written;
    });
}

void FolderServer::Settle(UINT64 number, HANDLE file) {
    const auto facts = Examine(file);
    if (!facts) return;
    // A time that was set stays, Windows does not move it any more when the file is closed.
    FILE_BASIC_INFO info{};
    info.LastWriteTime.QuadPart = static_cast<LONGLONG>(facts->modified);
    if (!SetFileInformationByHandle(file, FileBasicInfo, &info, sizeof info)) return;
    const std::scoped_lock guard(m_lock);
    const auto found = m_nodes.find(number);
    if (found == m_nodes.end()) return;
    found->second.modified = facts->modified;
    found->second.size = facts->size;
    found->second.written = StillWritten(found->second);
}

void FolderServer::Written(UINT64 number) {
    const std::scoped_lock guard(m_lock);
    if (const auto found = m_nodes.find(number); found != m_nodes.end()) found->second.written = true;
}

Fuse::Attributes FolderServer::Describe(const Fuse::RequestHeader& header, const Place& place, const FileFacts& facts, UINT32 changes) const {
    const UINT32 type = TypeOf(facts.attributes, facts.tag);
    UINT32 mode = 0777;
    if (type != Fuse::kLinkType) {
        mode = facts.mode ? *facts.mode & kPermissions : UsualMode(place.folder, type == Fuse::kDirectoryType);
        if ((m_folders[place.folder].readOnly && m_folders[place.folder].only.empty()) ||
            (type == Fuse::kFileType && facts.attributes & FILE_ATTRIBUTE_READONLY))
            mode &= ~kWritable;
    }
    Fuse::Attributes attributes{
        .number = NumberOf(place.folder, place.id ? place.id : IdOf(facts, place.path)),
        .size = facts.size,
        .blocks = facts.allocated / 512,
        .mode = type << 12 | mode,
        .links = facts.links,
        .user = header.user,
        .group = header.group,
        .device = (changes & kChanges) | (facts.id ? kNumbered : 0) | (m_disks[place.folder].lasting ? 0 : kReused),
        .blockSize = kBlock};
    if (type == Fuse::kLinkType)
        if (const auto target = ReadLink(place.path, m_folders[place.folder].path)) attributes.size = target->size();
    SetTime(facts.accessed, attributes.accessed, attributes.accessedNs);
    SetTime(facts.modified, attributes.modified, attributes.modifiedNs);
    SetTime(facts.changed ? facts.changed : facts.modified, attributes.changed, attributes.changedNs);
    return attributes;
}

Fuse::Attributes FolderServer::DescribeRoot(const Fuse::RequestHeader& header) const {
    Fuse::Attributes attributes{
        .number = Fuse::kRoot, .mode = Fuse::kDirectoryType << 12 | 0555, .links = 2, .user = header.user, .group = header.group, .blockSize = kBlock};
    SetTime(m_changed, attributes.accessed, attributes.accessedNs);
    SetTime(m_changed, attributes.modified, attributes.modifiedNs);
    SetTime(m_changed, attributes.changed, attributes.changedNs);
    return attributes;
}

FolderServer::Answered FolderServer::Init(Call& call) {
    Fuse::InitRequest wanted{};
    if (!call.Take(wanted) || wanted.major < Fuse::kMajor) return unexpected(Fuse::kInvalid);
    m_watched = false;
    Reset();
    return Give(
        call, Fuse::InitAnswer{
                  .major = Fuse::kMajor,
                  .minor = std::min(wanted.minor, Fuse::kMinor),
                  .readAhead = wanted.readAhead,
                  .flags = 0,
                  .background = 64,
                  .congestion = 48,
                  .mostWritten = kMostData,
                  .timeStep = 100,
                  .mostPages = kMostData / kBlock,
                  .alignment = 0,
                  .flags2 = 0,
                  .unused = {}});
}

FolderServer::Answered FolderServer::LookupNode(Call& call, UINT64 node) {
    if (node == Fuse::kRoot)
        return Give(
            call, Fuse::Entry{
                      .node = node,
                      .generation = 0,
                      .entryValid = Valid(),
                      .attributesValid = Valid(),
                      .entryValidNs = 0,
                      .attributesValidNs = 0,
                      .attributes = DescribeRoot(call.header)});
    const std::shared_lock still(m_moving);
    const Placed place = Locate(node);
    if (!place) return unexpected(place.error());
    const auto facts = Examine(place->path);
    if (!facts) return Windows();
    if (IdOf(*facts, place->path) != place->id) return unexpected(Fuse::kNoEntry);
    UINT64 parent = Fuse::kRoot;
    {
        const std::scoped_lock guard(m_lock);
        if (const auto found = m_nodes.find(node); found != m_nodes.end()) parent = found->second.parent;
    }
    return GiveEntry(call, parent, *place, *facts);
}

FolderServer::Answered FolderServer::Lookup(Call& call) {
    const auto name = call.TakeText();
    if (!name) return unexpected(Fuse::kInvalid);
    if (*name == ".") return LookupNode(call, call.header.node);  // macOS does ask for these
    if (*name == "..") {
        UINT64 parent = Fuse::kRoot;
        {
            const std::scoped_lock guard(m_lock);
            if (const auto found = m_nodes.find(call.header.node); found != m_nodes.end()) parent = found->second.parent;
        }
        return LookupNode(call, parent);
    }
    if (call.header.node == Fuse::kRoot) {
        const auto same = [&](const Folder& folder) {
            const std::wstring one = FromUtf8(folder.name), other = Compose(FromUtf8(*name));
            return !folder.ended && CompareStringOrdinal(one.c_str(), -1, other.c_str(), -1, TRUE) == CSTR_EQUAL;
        };
        const auto found = std::ranges::find_if(m_folders, same);
        if (found == m_folders.end()) return unexpected(Fuse::kNoEntry);
        const Place place{.path = TopOf(found->path), .name = {}, .folder = static_cast<std::size_t>(found - m_folders.begin())};
        const auto facts = Examine(place.path);
        return facts ? GiveEntry(call, Fuse::kRoot, place, *facts) : Answered(Windows());
    }
    const std::shared_lock still(m_moving);
    const Placed place = Child(call.header.node, *name, false);
    if (!place) return unexpected(place.error() == Fuse::kInvalid ? Fuse::kNoEntry : place.error());
    const auto facts = Examine(place->path);
    return facts ? GiveEntry(call, call.header.node, *place, *facts) : Answered(Windows());
}

UINT64 FolderServer::Valid() const { return m_watched ? kValidWatched : kValid; }

FolderServer::Answered FolderServer::GiveAttributes(Call& call, const Placed& place, std::optional<UINT32> known) {
    const auto found = FactsOf(call.header.node, place);
    if (!found) return unexpected(found.error());
    const UINT32 changes = ChangesOf(call.header.node, found->facts) & kChanges;
    // Apple's driver takes over a new size only from an answer to its own question, so it is made to ask.
    Fuse::AttributesAnswer answer{
        .valid = known.value_or(changes) == changes ? Valid() : 0,
        .validNs = 0,
        .padding = 0,
        .attributes = Describe(call.header, found->place, found->facts, changes)};
    // Apple's driver asks for the attributes when it wants to know whether a name is still good. As long as the
    // file is open it gets them, also when another one has the name by now, and would stay with the old one.
    if (!found->named) answer.attributes.device |= kElsewhere;
    return Give(call, answer);
}

FolderServer::Answered FolderServer::GetAttributes(Call& call) {
    if (call.header.node == Fuse::kRoot)
        return Give(call, Fuse::AttributesAnswer{.valid = Valid(), .validNs = 0, .padding = 0, .attributes = DescribeRoot(call.header)});
    const std::shared_lock still(m_moving);
    return GiveAttributes(call, Locate(call.header.node));
}

bool FolderServer::SetMode(HANDLE file, std::size_t folder, const FileFacts& facts, UINT32 mode) const {
    if (facts.link()) return true;
    mode &= kPermissions;
    if (!facts.directory()) {
        // Windows knows one permission of a file: whether it can be written.
        const DWORD attributes = mode & kWritable ? facts.attributes & ~FILE_ATTRIBUTE_READONLY : facts.attributes | FILE_ATTRIBUTE_READONLY;
        if (attributes != facts.attributes) {
            FILE_BASIC_INFO info{};
            info.FileAttributes = attributes ? attributes : FILE_ATTRIBUTE_NORMAL;
            if (!SetFileInformationByHandle(file, FileBasicInfo, &info, sizeof info)) return false;
        }
    }
    if (!m_disks[folder].modes || mode == (facts.mode ? *facts.mode & kPermissions : UsualMode(folder, facts.directory()))) return true;
    if (KeepMode(file, (facts.directory() ? Fuse::kDirectoryType : Fuse::kFileType) << 12 | mode)) return true;
    return ToGuestError(GetLastError()) == Fuse::kNotSupported;
}

bool FolderServer::Resize(HANDLE file, UINT64 size) {
    FILE_END_OF_FILE_INFO end{};
    end.EndOfFile.QuadPart = static_cast<LONGLONG>(size);
    return SetFileInformationByHandle(file, FileEndOfFileInfo, &end, sizeof end);
}

FolderServer::Answered FolderServer::SetAttributes(Call& call) {
    Fuse::SetAttributesRequest set{};
    if (!call.Take(set)) return unexpected(Fuse::kInvalid);
    if ((set.valid & ~Fuse::kFile) == (Fuse::kUser | Fuse::kGroup) && set.user == Fuse::kNobodyNew) {
        m_watched = true;
        if (call.header.node == Fuse::kRoot) return GetAttributes(call);
        const std::shared_lock still(m_moving);
        return GiveAttributes(call, Locate(call.header.node), set.group);
    }
    if (call.header.node == Fuse::kRoot) return unexpected(Fuse::kAccess);
    const std::shared_lock still(m_moving);
    const Placed place = Locate(call.header.node, true);
    if (!place && place.error() == Fuse::kReadOnly) return unexpected(Fuse::kReadOnly);

    Written(call.header.node);
    if (set.valid & Fuse::kSize) {
        auto file = set.valid & Fuse::kFile ? FindFile(set.file) : nullptr;
        if (!file || !file->handle) file = Changeable(call.header.node, place, FILE_WRITE_DATA);
        if (!file) return Windows();
        if (set.size > static_cast<UINT64>(std::numeric_limits<LONGLONG>::max())) return unexpected(Fuse::kTooBig);
        if (!Resize(file->handle.get(), set.size)) return Windows();
    }
    constexpr UINT32 kTimes = Fuse::kAccessed | Fuse::kModified | Fuse::kAccessedNow | Fuse::kModifiedNow;
    if (set.valid & (kTimes | Fuse::kMode)) {
        const auto file = Changeable(call.header.node, place, FILE_WRITE_ATTRIBUTES | (set.valid & Fuse::kMode ? FILE_WRITE_EA : 0));
        if (!file) return Windows();
        if (set.valid & Fuse::kMode) {
            const auto facts = Examine(file->handle.get());
            if (!facts || !SetMode(file->handle.get(), file->folder, *facts, set.mode)) return Windows();
        }
        if (set.valid & kTimes) {
            FILE_BASIC_INFO info{};  // 0: stays as it is
            if (set.valid & Fuse::kAccessedNow) info.LastAccessTime = Now();
            else if (set.valid & Fuse::kAccessed) info.LastAccessTime = ToFileTime(set.accessed, set.accessedNs);
            if (set.valid & Fuse::kModifiedNow) info.LastWriteTime = Now();
            else if (set.valid & Fuse::kModified) info.LastWriteTime = ToFileTime(set.modified, set.modifiedNs);
            if (!SetFileInformationByHandle(file->handle.get(), FileBasicInfo, &info, sizeof info)) return Windows();
        }
    }
    return GiveAttributes(call, place);
}

FolderServer::Answered FolderServer::Statistics(Call& call) {
    // For macOS all folders are one disk. Finder copies nothing that has no room there, so the one with the most room counts.
    ULARGE_INTEGER available{}, total{}, free{};
    for (const Folder& folder : m_folders) {
        ULARGE_INTEGER room{}, all{}, unused{};
        if (!folder.ended && !folder.unlisted && GetDiskFreeSpaceExW(TopOf(folder.path).c_str(), &room, &all, &unused) &&
            (!total.QuadPart || room.QuadPart > available.QuadPart)) {
            available = room;
            total = all;
            free = unused;
        }
    }
    return Give(
        call, Fuse::Statistics{
                  .blocks = total.QuadPart / kBlock,
                  .freeBlocks = free.QuadPart / kBlock,
                  .availableBlocks = available.QuadPart / kBlock,
                  .files = 0xFFFF'FFFF,
                  .freeFiles = 0xFFFF'FFFF,
                  .transfer = kMostData,
                  .nameLength = kLongestName,
                  .blockSize = kBlock,
                  .padding = 0,
                  .spare = {}});
}

// ---- Files and their contents ----

FolderServer::Answered FolderServer::Open(Call& call, bool directory) {
    Fuse::OpenRequest wanted{};
    if (!call.Take(wanted)) return unexpected(Fuse::kInvalid);
    if (call.header.node == Fuse::kRoot)
        return directory ? Give(call, Fuse::OpenAnswer{.file = AddFile({}, Fuse::kRoot, {}, 0, 0), .flags = 0, .padding = 0})
                         : Answered(unexpected(Fuse::kIsDirectory));

    const bool write = !directory && (wanted.flags & Fuse::kAccessMode || wanted.flags & Fuse::kTruncate);
    const std::shared_lock still(m_moving);
    const Placed place = Locate(call.header.node, write);
    if (!place) return unexpected(place.error());
    if (!directory && !(wanted.flags & Fuse::kTruncate))
        if (const auto number = OpenAgain(call.header.node, *place, write)) return Give(call, Fuse::OpenAnswer{.file = *number, .flags = 0, .padding = 0});
    DWORD access = GENERIC_READ | (write ? GENERIC_WRITE : 0), flags = FILE_FLAG_OPEN_REPARSE_POINT;
    FileHandle file = OpenFileAt(place->path, access, OPEN_EXISTING, flags);
    if (!file && write && GetLastError() == ERROR_ACCESS_DENIED) file = OpenFileAt(place->path, access = GENERIC_WRITE | FILE_READ_EA, OPEN_EXISTING, flags);
    if (!file) return Windows();
    const auto facts = Examine(file.get());
    if (!facts) return Windows();
    if (IdOf(*facts, place->path) != place->id) return unexpected(Fuse::kNoEntry);
    if (facts->link()) return unexpected(Fuse::kLoop);
    if (facts->directory() != directory) return unexpected(directory ? Fuse::kNotDirectory : Fuse::kIsDirectory);
    if (facts->tag) {  // one whose contents Windows has to bring first (OneDrive)
        file = OpenFileAt(place->path, access, OPEN_EXISTING, flags = 0);
        if (!file) return Windows();
    }
    if (wanted.flags & Fuse::kTruncate) {
        Written(call.header.node);
        if (!Resize(file.get(), 0)) return Windows();
    }
    return Give(call, Fuse::OpenAnswer{.file = AddFile(std::move(file), call.header.node, *place, access, flags), .flags = 0, .padding = 0});
}

FolderServer::Answered FolderServer::Create(Call& call) {
    Fuse::CreateRequest wanted{};
    const bool whole = call.Take(wanted);
    const auto name = call.TakeText();
    if (!whole || !name || call.out.size() < sizeof(Fuse::Entry) + sizeof(Fuse::OpenAnswer)) return unexpected(Fuse::kInvalid);
    const std::shared_lock still(m_moving);
    const Placed place = Child(call.header.node, *name, true);
    if (!place) return unexpected(place.error());
    FileHandle file = OpenFileAt(
        place->path, GENERIC_READ | GENERIC_WRITE, wanted.flags & Fuse::kExclusive ? CREATE_NEW : OPEN_ALWAYS, FILE_FLAG_OPEN_REPARSE_POINT);
    if (!file) return Windows();
    const bool existed = GetLastError() == ERROR_ALREADY_EXISTS;
    auto facts = Examine(file.get());
    if (!facts) return Windows();
    if (facts->link()) return unexpected(Fuse::kLoop);
    if (facts->directory()) return unexpected(Fuse::kIsDirectory);
    if (existed && wanted.flags & Fuse::kTruncate) {
        if (!Resize(file.get(), 0)) return Windows();
        facts->size = 0;
    }
    if (!existed) {
        if (!SetMode(file.get(), place->folder, *facts, wanted.mode & ~wanted.mask)) return Windows();
        facts = Examine(file.get());
        if (!facts) return Windows();
    }
    const auto entry = GiveEntry(call, call.header.node, *place, *facts);
    if (!entry) return entry;
    Fuse::Entry made{};
    std::memcpy(&made, call.out.data(), sizeof made);
    Written(made.node);
    return Give(
        call,
        Fuse::OpenAnswer{
            .file = AddFile(std::move(file), made.node, *place, GENERIC_READ | GENERIC_WRITE, FILE_FLAG_OPEN_REPARSE_POINT), .flags = 0, .padding = 0},
        *entry);
}

FolderServer::Answered FolderServer::Release(Call& call) {
    Fuse::ReleaseRequest release{};
    if (!call.Take(release)) return unexpected(Fuse::kInvalid);
    std::shared_ptr<File> file;
    bool settle = false;
    {
        const std::scoped_lock guard(m_lock);
        const auto found = m_files.find(release.file);
        if (found == m_files.end()) return unexpected(Fuse::kBadFile);
        file = std::move(found->second);
        m_files.erase(found);
        if (const auto node = m_nodes.find(file->node); node != m_nodes.end()) {
            std::erase(node->second.open, release.file);
            Last(node->second, *file);
            settle = file->write && node->second.written && !StillWritten(node->second);
        }
    }
    if (settle) Settle(file->node, file->handle.get());
    ++m_closing;
    call.closing = std::shared_ptr<void>(file.get(), [this, file](void*) mutable {
        file.reset();
        if (!--m_closing) m_closing.notify_all();
    });
    return 0u;
}

FolderServer::Answered FolderServer::Read(Call& call) {
    Fuse::ReadRequest read{};
    if (!call.Take(read)) return unexpected(Fuse::kInvalid);
    const auto file = FindFile(read.file);
    if (!file || !file->handle) return unexpected(Fuse::kBadFile);
    OVERLAPPED place = At(read.offset);
    DWORD done = 0;
    if (!ReadFile(file->handle.get(), call.out.data(), std::min(read.size, static_cast<UINT32>(call.out.size())), &done, &place) &&
        GetLastError() != ERROR_HANDLE_EOF)
        return Windows();
    return static_cast<UINT32>(done);
}

FolderServer::Answered FolderServer::Write(Call& call) {
    Fuse::WriteRequest write{};
    if (!call.Take(write) || write.size > call.in.size()) return unexpected(Fuse::kInvalid);
    const auto file = FindFile(write.file);
    if (!file || !file->handle) return unexpected(Fuse::kBadFile);
    if (m_folders[file->folder].readOnly) return unexpected(Fuse::kReadOnly);  // since it was opened
    if (!file->written.exchange(true)) Written(file->node);
    OVERLAPPED place = At(write.offset);
    DWORD done = 0;
    if (!WriteFile(file->handle.get(), call.in.data(), write.size, &done, &place)) return Windows();
    return Give(call, Fuse::WriteAnswer{.size = done, .padding = 0});
}

FolderServer::Answered FolderServer::Sync(Call& call) {
    Fuse::SyncRequest sync{};
    if (!call.Take(sync)) return unexpected(Fuse::kInvalid);
    const auto file = FindFile(sync.file);
    if (!file || !file->handle) return unexpected(Fuse::kBadFile);
    if (!(sync.flags & Fuse::kSyncAsked)) return 0u;  // Windows has all of it, and writes it to the disk in its own time
    // One opened to read has nothing to write.
    return Done(FlushFileBuffers(file->handle.get()) || GetLastError() == ERROR_ACCESS_DENIED);
}

FolderServer::Answered FolderServer::Seek(Call& call) {
    Fuse::SeekRequest seek{};
    if (!call.Take(seek)) return unexpected(Fuse::kInvalid);
    const auto file = FindFile(seek.file);
    LARGE_INTEGER size{};
    if (!file || !file->handle || !GetFileSizeEx(file->handle.get(), &size)) return unexpected(Fuse::kBadFile);
    if (seek.whence != Fuse::kSeekData && seek.whence != Fuse::kSeekHole) return unexpected(Fuse::kInvalid);
    constexpr int kPastEnd = 6;  // ENXIO
    if (seek.offset >= static_cast<UINT64>(size.QuadPart)) return unexpected(kPastEnd);
    // The holes of a file are not told: all of it is data, up to the end.
    return Give(call, seek.whence == Fuse::kSeekData ? seek.offset : static_cast<UINT64>(size.QuadPart));
}

// ---- Directories ----

FolderServer::Answered FolderServer::ReadDirectory(Call& call) {
    Fuse::ReadRequest read{};
    if (!call.Take(read)) return unexpected(Fuse::kInvalid);
    const auto file = FindFile(read.file);
    if (!file) return unexpected(Fuse::kBadFile);
    const std::scoped_lock guard(file->lock);
    if (read.offset == 0) {
        file->names.clear();
        if (file->handle) {
            const auto listed = List(file->handle.get());
            if (!listed) return Windows();
            const std::vector<std::shared_ptr<Aside>> asides = [&] {
                const std::scoped_lock all(m_lock);
                return Asides();
            }();
            for (const Listed& one : *listed) {
                if (std::ranges::any_of(asides, [&](const auto& aside) { return aside->path.ends_with(L'\\' + one.name); })) continue;
                const bool above = file->top && one.name == L"..";  // what is there is none of the guest's business
                if (file->top && !above && one.name != L"." && !Told(m_folders[file->folder], one.name)) continue;
                file->names.push_back({ToGuest(one.name), above ? Fuse::kRoot : NumberOf(file->folder, one.id ? one.id : 2), TypeOf(one.attributes, one.tag)});
            }
        } else {
            file->names = {{".", Fuse::kRoot, Fuse::kDirectoryType}, {"..", Fuse::kRoot, Fuse::kDirectoryType}};
            for (std::size_t i = 0; i < m_folders.size(); ++i)
                if (const auto facts = m_folders[i].ended || m_folders[i].unlisted ? std::nullopt : Examine(TopOf(m_folders[i].path)))
                    file->names.push_back({m_folders[i].name, NumberOf(i, IdOf(*facts, TopOf(m_folders[i].path))), Fuse::kDirectoryType});
        }
    }
    const std::span<BYTE> out = call.out.first(std::min<std::size_t>(read.size, call.out.size()));
    std::size_t used = 0;
    for (std::size_t i = static_cast<std::size_t>(std::min<UINT64>(read.offset, file->names.size())); i < file->names.size(); ++i) {
        const Name& name = file->names[i];
        const std::size_t size = (sizeof(Fuse::DirectoryEntry) + name.text.size() + 7) & ~std::size_t{7};
        if (used + size > out.size()) {
            if (!used) return unexpected(Fuse::kInvalid);
            break;
        }
        const Fuse::DirectoryEntry entry{.number = name.number, .next = i + 1, .nameLength = static_cast<UINT32>(name.text.size()), .type = name.type};
        std::memset(out.data() + used + size - 8, 0, 8);
        std::memcpy(out.data() + used, &entry, sizeof entry);
        std::memcpy(out.data() + used + sizeof entry, name.text.data(), name.text.size());
        used += size;
    }
    return static_cast<UINT32>(used);
}

FolderServer::Answered FolderServer::Make(Call& call) {
    Fuse::MakeDirectoryRequest wanted{};
    const bool whole = call.Take(wanted);
    const auto name = call.TakeText();
    if (!whole || !name) return unexpected(Fuse::kInvalid);
    const std::shared_lock still(m_moving);
    const Placed place = Child(call.header.node, *name, true);
    if (!place) return unexpected(place.error());
    if (!CreateDirectoryW(place->path.c_str(), nullptr)) return Windows();
    auto facts = Examine(place->path);
    const UINT32 mode = wanted.mode & ~wanted.mask & kPermissions;
    if (facts && mode != UsualMode(place->folder, true)) {
        if (const FileHandle made = OpenFileAt(place->path, FILE_WRITE_ATTRIBUTES | FILE_READ_EA | FILE_WRITE_EA))
            (void)SetMode(made.get(), place->folder, *facts, mode);
        facts = Examine(place->path);
    }
    return facts ? GiveEntry(call, call.header.node, *place, *facts) : Answered(Windows());
}

FolderServer::Answered FolderServer::Symlink(Call& call) {
    const auto name = call.TakeText(), target = call.TakeText();
    if (!name || !target) return unexpected(Fuse::kInvalid);
    const std::shared_lock still(m_moving);
    const Placed place = Child(call.header.node, *name, true);
    if (!place) return unexpected(place.error());
    if (!MakeLink(place->path, std::string(*target))) return Windows();
    const auto facts = Examine(place->path);
    return facts ? GiveEntry(call, call.header.node, *place, *facts) : Answered(Windows());
}

FolderServer::Answered FolderServer::ReadLinkOf(Call& call) {
    const std::shared_lock still(m_moving);
    const Placed place = Locate(call.header.node);
    if (!place) return unexpected(place.error());
    const auto target = ReadLink(place->path, m_folders[place->folder].path);
    if (!target) return Windows();
    if (target->size() > call.out.size()) return unexpected(Fuse::kNameTooLong);
    std::memcpy(call.out.data(), target->data(), target->size());
    return static_cast<UINT32>(target->size());
}

FolderServer::Answered FolderServer::Link(Call& call) {
    Fuse::LinkRequest from{};
    const bool whole = call.Take(from);
    const auto name = call.TakeText();
    if (!whole || !name) return unexpected(Fuse::kInvalid);
    const std::shared_lock still(m_moving);
    const Placed source = Locate(from.node, true), place = Child(call.header.node, *name, true);
    if (!source) return unexpected(source.error());
    if (!place) return unexpected(place.error());
    if (!CreateHardLinkW(place->path.c_str(), source->path.c_str(), nullptr)) return Windows();
    const auto facts = Examine(place->path);
    return facts ? GiveEntry(call, call.header.node, *place, *facts) : Answered(Windows());
}

FolderServer::Answered FolderServer::Unlink(Call& call, bool directory) {
    const auto name = call.TakeText();
    if (!name) return unexpected(Fuse::kInvalid);
    // Where the next file gets the number of this one, there must be no next one before this one is known to be gone.
    std::shared_lock still(m_moving, std::defer_lock);
    std::unique_lock alone(m_moving, std::defer_lock);
    if (const Placed above = Locate(call.header.node, true); !above) return unexpected(above.error());
    else if (m_disks[above->folder].lasting) still.lock();
    else alone.lock();
    const Placed place = Child(call.header.node, *name, true);
    if (!place) return unexpected(place.error());
    const auto facts = Examine(place->path);
    if (!facts) return Windows();
    if (facts->directory() != directory) return unexpected(directory ? Fuse::kNotDirectory : Fuse::kIsDirectory);
    if (!SetAside(*place, *facts) && !Remove(place->path)) {
        const auto error = Windows();
        if (GetLastError() != ERROR_DIR_NOT_EMPTY || !LiftAsides(place->path) || !Remove(place->path)) return error;
    }
    Gone(place->folder, IdOf(*facts, place->path), call.header.node, place->name);
    return 0u;
}

FolderServer::Answered FolderServer::Move(Call& call) {
    Fuse::Rename2Request wanted{};
    Fuse::RenameRequest plain{};
    const bool second = call.header.request == Fuse::kRename2;
    const bool whole = second ? call.Take(wanted) : call.Take(plain);
    if (!second) wanted.directory = plain.directory;
    const auto from = call.TakeText(), to = call.TakeText();
    if (!whole || !from || !to || wanted.flags & ~Fuse::kRenameNoReplace) return unexpected(Fuse::kInvalid);

    const auto move = [&](bool letGo, bool& refused) -> Answered {
        const std::scoped_lock alone(m_moving);
        const Placed source = Child(call.header.node, *from, true), place = Child(wanted.directory, *to, true);
        if (!source) return unexpected(source.error());
        if (!place) return unexpected(place.error());
        return MoveName(*source, *place, call.header.node, wanted.directory, !(wanted.flags & Fuse::kRenameNoReplace), letGo, refused);
    };
    bool refused = false;
    {
        const std::shared_lock handles(m_handles);
        const Answered moved = move(false, refused);
        if (!refused) return moved;
    }
    const std::scoped_lock handles(m_handles);
    return move(true, refused);
}

FolderServer::Answered FolderServer::MoveName(const Place& source, const Place& place, UINT64 from, UINT64 to, bool replace, bool letGo, bool& refused) {
    const auto facts = Examine(source.path);
    if (!facts) return Windows();
    const auto there = Examine(place.path);
    const bool same = there && source.folder == place.folder && IdOf(*there, place.path) == IdOf(*facts, source.path);  // another way to write its name
    if (there && !same) {
        if (!replace) return unexpected(Fuse::kExists);
        if (there->directory() && !facts->directory()) return unexpected(Fuse::kIsDirectory);
        if (!there->directory() && facts->directory()) return unexpected(Fuse::kNotDirectory);
        // Windows replaces files only. An empty directory makes room, another one refuses.
        if (there->directory() && !Remove(place.path)) return Windows();
    }
    const bool aside = there && !same && SetAside(place, *there);
    std::vector<Held> held = letGo ? LetGo(source, *facts) : std::vector<Held>{};
    const bool moved = Rename(source.path, place.path, replace);
    const DWORD error = GetLastError();
    if (!moved) {
        if (aside) PutBack(place, *there);
        TakeBack(held);
        refused = !letGo && facts->directory() && (error == ERROR_ACCESS_DENIED || error == ERROR_SHARING_VIOLATION);
        return unexpected(ToGuestError(error));
    }
    if (same && from == to && source.name != place.name) Respell(place);
    if (there && !same) Gone(place.folder, IdOf(*there, place.path), to, place.name);
    if (source.folder == place.folder) {
        const auto now = m_disks[place.folder].lasting ? facts : Examine(place.path);
        const UINT64 id = IdOf(*facts, source.path), next = now ? IdOf(*now, place.path) : id;
        if (id != next) Renumber(source.folder, id, next);
        Moved(source.folder, next, to, place.name);
    } else {  // the number of a node belongs to one shared folder: macOS looks for it again
        Gone(source.folder, IdOf(*facts, source.path), from, source.name);
    }
    if (facts->directory()) {
        const auto follow = [&](std::wstring& path) {
            if (path.size() > source.path.size() && path.starts_with(source.path) && path[source.path.size()] == L'\\')
                path.replace(0, source.path.size(), place.path);
        };
        for (Held& one : held) follow(one.path);
        TakeBack(held);
        const std::scoped_lock guard(m_lock);
        for (const auto& one : Asides()) follow(one->path);
    }
    return 0u;
}

// exFAT says that it has changed a name when only the case of its letters is another one, and leaves it.
void FolderServer::Respell(const Place& place) {
    WIN32_FIND_DATAW found{};
    const HANDLE search = FindFirstFileW(place.path.c_str(), &found);
    if (search == INVALID_HANDLE_VALUE) return;
    FindClose(search);
    if (place.name == found.cFileName) return;
    const std::wstring between = std::format(L"{}.{:x}~", place.path, GetTickCount64());
    if (Rename(place.path, between, false) && !Rename(between, place.path, false))
        (void)Rename(between, place.path.substr(0, place.path.size() - place.name.size()) + found.cFileName, false);
}

// ---- Extended attributes ----

FolderServer::Answered FolderServer::GetExtended(Call& call) {
    Fuse::GetExtendedRequest wanted{};
    const bool whole = call.Take(wanted);
    const auto name = call.TakeText();
    if (!whole || !name) return unexpected(Fuse::kInvalid);
    if (call.header.node == Fuse::kRoot) return unexpected(Fuse::kNoData);
    const auto stream = ToWindows(*name);
    if (!stream || *stream == kFromInternet) return unexpected(Fuse::kNoData);
    const std::shared_lock still(m_moving);
    const Placed place = Locate(call.header.node);
    if (!place) return unexpected(place.error());
    if (!m_disks[place->folder].streams) return unexpected(Fuse::kNotSupported);  // macOS makes a file ._name for them
    const FileHandle file = OpenFileAt(StreamPath(place->path, *stream), GENERIC_READ, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT);
    if (!file)
        return unexpected(
            GetLastError() == ERROR_FILE_NOT_FOUND ? Fuse::kNoData
            : GetLastError() == ERROR_INVALID_NAME ? Fuse::kNotSupported
                                                   : ToGuestError(GetLastError()));
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file.get(), &size)) return Windows();
    if (size.QuadPart > kMostData) return unexpected(Fuse::kTooBig);
    if (!wanted.size) return Give(call, Fuse::GetExtendedAnswer{.size = static_cast<UINT32>(size.QuadPart), .padding = 0});
    if (static_cast<UINT64>(size.QuadPart) > std::min<UINT64>(wanted.size, call.out.size())) return unexpected(Fuse::kRange);
    DWORD done = 0;
    if (!ReadFile(file.get(), call.out.data(), static_cast<DWORD>(size.QuadPart), &done, nullptr)) return Windows();
    return static_cast<UINT32>(done);
}

FolderServer::Answered FolderServer::SetExtended(Call& call) {
    Fuse::SetExtendedRequest wanted{};
    const bool whole = call.Take(wanted);
    const auto name = call.TakeText();
    if (!whole || !name || wanted.size > call.in.size()) return unexpected(Fuse::kInvalid);
    if (call.header.node == Fuse::kRoot) return unexpected(Fuse::kAccess);
    const auto stream = ToWindows(*name);
    if (!stream || *stream == kFromInternet) return unexpected(Fuse::kAccess);
    const std::shared_lock still(m_moving);
    const Placed place = Locate(call.header.node, true);
    if (!place) return unexpected(place.error());
    if (!m_disks[place->folder].streams) return unexpected(Fuse::kNotSupported);  // macOS makes a file ._name for them
    if (!Examine(place->path)) return Windows();  // a stream would make its file
    const DWORD disposition = wanted.flags & Fuse::kExtendedCreate ? CREATE_NEW : wanted.flags & Fuse::kExtendedReplace ? OPEN_EXISTING : OPEN_ALWAYS;
    const FileHandle file = OpenFileAt(StreamPath(place->path, *stream), GENERIC_WRITE, disposition, FILE_FLAG_OPEN_REPARSE_POINT);
    if (!file)
        return unexpected(
            GetLastError() == ERROR_FILE_NOT_FOUND ? Fuse::kNoData
            : GetLastError() == ERROR_INVALID_NAME ? Fuse::kNotSupported
                                                   : ToGuestError(GetLastError()));
    FILE_BASIC_INFO untouched{};  // the time of the file is that of its contents; a stream made empty while it is opened would change it
    untouched.LastWriteTime.QuadPart = untouched.LastAccessTime.QuadPart = -1;
    SetFileInformationByHandle(file.get(), FileBasicInfo, &untouched, sizeof untouched);
    DWORD done = 0;
    return Done(WriteFile(file.get(), call.in.data(), wanted.size, &done, nullptr) && done == wanted.size && Resize(file.get(), wanted.size));
}

FolderServer::Answered FolderServer::ListExtended(Call& call) {
    Fuse::GetExtendedRequest wanted{};
    if (!call.Take(wanted)) return unexpected(Fuse::kInvalid);
    std::string names;
    if (call.header.node != Fuse::kRoot) {
        const std::shared_lock still(m_moving);
        const Placed place = Locate(call.header.node);
        if (!place) return unexpected(place.error());
        if (!m_disks[place->folder].streams) return unexpected(Fuse::kNotSupported);  // macOS makes a file ._name for them
        const auto streams = Streams(place->path);
        if (!streams) return Windows();
        for (const Stream& stream : *streams)
            if (stream.name != kFromInternet) (names += ToGuest(stream.name)) += '\0';
    }
    if (names.size() > kLongestAttribute) return unexpected(Fuse::kTooBig);
    if (!wanted.size) return Give(call, Fuse::GetExtendedAnswer{.size = static_cast<UINT32>(names.size()), .padding = 0});
    if (names.size() > std::min<std::size_t>(wanted.size, call.out.size())) return unexpected(Fuse::kRange);
    std::memcpy(call.out.data(), names.data(), names.size());
    return static_cast<UINT32>(names.size());
}

FolderServer::Answered FolderServer::RemoveExtended(Call& call) {
    const auto name = call.TakeText();
    if (!name) return unexpected(Fuse::kInvalid);
    if (call.header.node == Fuse::kRoot) return unexpected(Fuse::kNoData);
    const auto stream = ToWindows(*name);
    if (!stream || *stream == kFromInternet) return unexpected(Fuse::kNoData);
    const std::shared_lock still(m_moving);
    const Placed place = Locate(call.header.node, true);
    if (!place) return unexpected(place.error());
    if (!m_disks[place->folder].streams) return unexpected(Fuse::kNotSupported);  // macOS makes a file ._name for them
    if (Remove(StreamPath(place->path, *stream))) return 0u;
    return unexpected(GetLastError() == ERROR_FILE_NOT_FOUND ? Fuse::kNoData : ToGuestError(GetLastError()));
}

}  // namespace WM::Share
