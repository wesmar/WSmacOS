// WSmacOS © 2026 Marek Wesołowski - wesmar
// Folders of Windows as a file system for macOS: answers the requests of FUSE, from any number of
// threads at once.
//
// The root holds one folder for each that is shared. The guest is not trusted: it names files by the
// numbers it got here and by single names, a path of its own is never taken, and links are not
// followed on this side - a link of Windows is shown as what it is, macOS follows it by itself.
#pragma once
#include "share/Fuse.h"
#include "share/WindowsFile.h"
#include <atomic>
#include <expected>
#include <functional>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace WM::Share {

struct Folder {
    std::wstring path;  // \\?\..., without a \ at the end
    std::string name;   // as macOS sees it, UTF-8
    bool readOnly = false;
    bool unlisted = false;           // found by its name, and in no list of what is shared
    std::vector<std::wstring>
        only;            // all that macOS learns of in it, when there is anything; then it only looks as if it could be written, for copies take that over
    bool ended = false;  // no longer shared; numbers of files still name its place in the list
};

class FolderServer {
public:
    // Read or written at once. Apple's driver has room for 128 pieces of a request, four of them are headers, and
    // a piece may be one page. With 512 KiB it fails as soon as the free memory of macOS lies in single pages.
    static constexpr UINT32 kMostData = 256 * 1024;
    static constexpr UINT32 kMostRequest = kMostData + 64 * 1024;  // room for a request or an answer

    explicit FolderServer(std::vector<Folder> folders);
    ~FolderServer();
    FolderServer(const FolderServer&) = delete;
    FolderServer& operator=(const FolderServer&) = delete;

    // These are shared from now on. Files that are open in a folder that is not among them any more are closed.
    void Change(const std::vector<Folder>& folders);

    // `request` is all of one request; the length of the answer, 0 when none is due. `closing` is to be let
    // go once the answer is given: Windows takes longer to close a file than for all the rest.
    UINT32 Answer(std::span<const BYTE> request, std::span<BYTE> answer, std::shared_ptr<void>& closing);

private:
    struct Key {  // of a file: the same for all its names
        std::size_t folder;
        UINT64 id;
        bool operator==(const Key&) const = default;
    };
    struct KeyHash {
        std::size_t operator()(const Key& key) const noexcept { return std::hash<UINT64>{}(key.id * 31 + key.folder); }
    };
    // A file that has lost its name while it was open, under another one. It is removed with this.
    struct Aside {
        std::wstring path;  // none: it got its name back
        ~Aside() { if (!path.empty()) (void)Remove(path); }
    };
    struct Node {
        UINT64 parent;
        std::wstring name;  // empty: the shared folder itself
        Key key;
        bool directory = false;    // what was found there last; a link is none
        bool gone = false;         // removed or replaced: another file may have its name now
        std::shared_ptr<Aside> aside;  // until it is closed
        UINT64 lookups = 0;        // by the guest, until it forgets them
        std::size_t children = 0;  // nodes that find their place through this one
        UINT64 modified = 0, size = 0;  // when the guest was last told of them
        UINT32 changes = 0;             // of the contents, made by others than the guest
        bool written = false;           // by the guest, since it was told
        std::vector<UINT64> open;  // its files in m_files
    };
    struct Name {  // in a directory
        std::string text;
        UINT64 number;
        UINT32 type;
    };
    struct File {
        std::shared_ptr<Aside> aside;  // let go after the handle
        FileHandle handle;        // none: the root
        DWORD access = 0, flags = 0;  // as it was opened
        UINT64 node = 0;
        std::size_t folder = 0;
        bool top = false;         // a shared folder itself
        bool write = false;       // can be written through this handle, and read
        std::atomic<bool> written = false;  // it was
        std::mutex lock;          // the names
        std::vector<Name> names;  // of a directory, as they were when the guest began to read
    };
    struct Place {
        std::wstring path, name;  // no name: the shared folder itself
        std::size_t folder = 0;
        UINT64 id = 0;            // of a node: the file that should be there
    };
    // A request being answered: what is left of it, and the answer behind its header.
    struct Call {
        const Fuse::RequestHeader& header;
        std::span<const BYTE> in;
        std::span<BYTE> out;
        std::shared_ptr<void>& closing;

        template <class T> [[nodiscard]] bool Take(T& value);
        [[nodiscard]] std::optional<std::string_view> TakeText();  // up to its 0
    };
    // The length of the answer, or an error of Fuse::Error.
    using Answered = std::expected<UINT32, int>;
    using Placed = std::expected<Place, int>;

    Answered Dispatch(Call& call);
    Answered Init(Call& call);
    Answered Lookup(Call& call);
    Answered LookupNode(Call& call, UINT64 node);  // a file the guest knows, once more
    Answered GetAttributes(Call& call);
    Answered SetAttributes(Call& call);
    Answered Open(Call& call, bool directory);
    Answered Create(Call& call);
    Answered Make(Call& call);  // a directory
    Answered Symlink(Call& call);
    Answered ReadLinkOf(Call& call);
    Answered Unlink(Call& call, bool directory);
    Answered Move(Call& call);
    Answered Link(Call& call);
    Answered Read(Call& call);
    Answered Write(Call& call);
    Answered ReadDirectory(Call& call);
    Answered Sync(Call& call);
    Answered Seek(Call& call);
    Answered Release(Call& call);
    Answered ForgetMany(Call& call);
    Answered Statistics(Call& call);
    Answered GetExtended(Call& call);
    Answered SetExtended(Call& call);
    Answered ListExtended(Call& call);
    Answered RemoveExtended(Call& call);

    template <class T> static Answered Give(Call& call, const T& value, UINT32 at = 0);
    static std::unexpected<int> Windows();  // the last error
    // A call of Windows that succeeded has nothing more to say.
    static Answered Done(bool good) { return good ? Answered(0u) : Answered(Windows()); }

    // Where a file is now. For writing: not in a read-only folder, and not the root.
    Placed Locate(UINT64 node, bool write = false);
    // A name in a directory, as Windows has it: an existing file keeps its way to write accents.
    Placed Child(UINT64 directory, std::string_view name, bool write);
    [[nodiscard]] std::shared_ptr<File> FindFile(UINT64 number);
    // `access` and `flags` are those it was opened with.
    UINT64 AddFile(FileHandle handle, UINT64 node, const Place& place, DWORD access, DWORD flags);
    // One more number for a file the guest has open already: macOS opens each new file a second time, and Windows is slow at it.
    std::optional<UINT64> OpenAgain(UINT64 node, const Place& place, bool write);
    Answered GiveEntry(Call& call, UINT64 parent, const Place& place, const FileFacts& facts, UINT32 at = 0);
    void Forget(UINT64 node, UINT64 lookups);
    void Moved(std::size_t folder, UINT64 id, UINT64 parent, const std::wstring& name);
    void Gone(std::size_t folder, UINT64 id, UINT64 parent, const std::wstring& name);
    void Renumber(std::size_t folder, UINT64 id, UINT64 now);  // exFAT: a file has the number of its place in a directory
    // Where a name does not go before the file is closed, one that the guest has open gets another name, as NFS does
    // it, and is removed when it is closed. In a folder of WSL it would even take the next file of that name along.
    bool SetAside(const Place& place, const FileFacts& facts);
    void PutBack(const Place& place, const FileFacts& facts);
    // With the lock: those that are still there.
    std::vector<std::shared_ptr<Aside>> Asides();
    bool LiftAsides(const std::wstring& directory);  // one level up, so that the directory can go
    // Windows moves no directory while a file in it is open. Those that only the guest has open are closed for
    // that moment. With m_handles and m_moving held alone.
    struct Held {
        std::shared_ptr<File> file;
        std::wstring path;
    };
    std::vector<Held> LetGo(const Place& directory, const FileFacts& top);
    static void TakeBack(const std::vector<Held>& held);
    static FileHandle OpenLike(const File& file, const std::wstring& path);
    Answered MoveName(const Place& source, const Place& place, UINT64 from, UINT64 to, bool replace, bool letGo, bool& refused);
    static void Respell(const Place& place);
    // With the lock: a file whose number was the last one that is open.
    static void Last(Node& node, File& file);
    void Reset();  // the guest starts again and knows nothing
    // With the lock: a node nobody needs goes, and with it the ones it was the last child of.
    void Prune(UINT64 node);
    // The facts of a node, through one of its open files where the name is gone or another file's by now.
    struct Found {
        FileFacts facts;
        Place place;
        bool named = true;  // it was found by its name
    };
    std::expected<Found, int> FactsOf(UINT64 node, const Placed& place);
    // `known`: the changes that the guest has taken over. If there are others, the answer is old at once.
    Answered GiveAttributes(Call& call, const Placed& place, std::optional<UINT32> known = {});
    [[nodiscard]] UINT64 Valid() const;
    // A handle to change a node, `access` as for CreateFile, or one of its open files.
    std::shared_ptr<File> Changeable(UINT64 node, const Placed& place, DWORD access);
    // Sets the permissions; what the file system cannot keep is let go.
    bool SetMode(HANDLE file, std::size_t folder, const FileFacts& facts, UINT32 mode) const;
    // Those of a file that none are kept for. Where they cannot be kept, programs of the Mac start all the same.
    [[nodiscard]] UINT32 UsualMode(std::size_t folder, bool directory) const { return directory || !m_disks[folder].modes ? 0755u : 0644u; }
    static bool Resize(HANDLE file, UINT64 size);

    // macOS keeps the contents of files in its memory, and Apple's driver never asks whether they are still
    // true. Our kext in the guest does: it looks at the number of changes, which it finds in the attributes of a file.
    UINT32 ChangesOf(UINT64 node, const FileFacts& facts);
    void Written(UINT64 node);
    void Settle(UINT64 node, HANDLE file);  // the guest has written and closes the file: what it is like now is known to the guest
    [[nodiscard]] bool StillWritten(const Node& node) const;  // under the lock

    [[nodiscard]] UINT64 NumberOf(std::size_t folder, UINT64 id) const;
    [[nodiscard]] Fuse::Attributes Describe(const Fuse::RequestHeader& header, const Place& place, const FileFacts& facts, UINT32 changes) const;
    [[nodiscard]] Fuse::Attributes DescribeRoot(const Fuse::RequestHeader& header) const;

    static bool Told(const Folder& folder, const std::wstring& name);  // whether macOS may know of this at its top
    void Add(const Folder& folder);
    // Changed only with m_handles held alone, as is m_disks.
    std::vector<Folder> m_folders;
    UINT64 m_changed = 0;            // the time of the root, FILETIME
    struct Disk {        // what the file system of a folder can do
        UINT64 mixed = 0;    // into the numbers of its files
        bool lasting = false;  // no other file ever gets the number of a file
        bool leaving = false;  // a name goes at once, also that of an open file
        bool modes = false;    // room for the permissions of a file
        bool streams = false;  // for extended attributes
    };
    std::vector<Disk> m_disks;       // one a folder
    std::atomic<bool> m_watched = false;  // our kext looks after the guest's memory
    std::shared_mutex m_handles;     // before m_moving; held alone while open files are closed for a moment
    std::shared_mutex m_moving;      // held alone while a name moves: nobody else is then on the way through it
    std::atomic<UINT32> m_closing = 0;  // files that are closed after their answer was given
    std::mutex m_lock;               // everything below
    UINT64 m_nextNode = Fuse::kRoot + 1, m_nextFile = 1;
    std::unordered_map<UINT64, Node> m_nodes;
    std::unordered_map<Key, UINT64, KeyHash> m_numbers;
    std::unordered_map<UINT64, std::shared_ptr<File>> m_files;
    std::vector<std::weak_ptr<Aside>> m_asides;
};

}  // namespace WM::Share
