// WSmacOS © 2026 Marek Wesołowski - wesmar
// The part of the FUSE protocol 7.36 (include/uapi/linux/fuse.h) that the virtiofs driver of macOS
// speaks. Everything is little-endian, the error numbers are those of Linux.
#pragma once
#include <Windows.h>

namespace WM::Share::Fuse {

inline constexpr UINT32 kMajor = 7, kMinor = 36;
inline constexpr UINT64 kRoot = 1;  // the number of the root

enum Request : UINT32 {
    kLookup = 1, kForget = 2, kGetAttributes = 3, kSetAttributes = 4, kReadLink = 5, kSymlink = 6, kMakeDirectory = 9, kUnlink = 10, kRemoveDirectory = 11,
    kRename = 12, kLink = 13, kOpen = 14, kRead = 15, kWrite = 16, kStatistics = 17, kRelease = 18, kSync = 20, kSetExtended = 21, kGetExtended = 22,
    kListExtended = 23, kRemoveExtended = 24, kFlush = 25, kInit = 26, kOpenDirectory = 27, kReadDirectory = 28, kReleaseDirectory = 29, kSyncDirectory = 30,
    kCreate = 35, kDestroy = 38, kForgetMany = 42, kRename2 = 45, kSeek = 46
};

enum Error : int {
    kNoEntry = 2,
    kInputOutput = 5,
    kBadFile = 9,
    kNoMemory = 12,
    kAccess = 13,
    kBusy = 16,
    kExists = 17,
    kOtherDevice = 18,
    kNotDirectory = 20,
    kIsDirectory = 21,
    kInvalid = 22,
    kTooManyFiles = 24,
    kTooBig = 27,
    kNoSpace = 28,
    kReadOnly = 30,
    kManyLinks = 31,
    kRange = 34,
    kNameTooLong = 36,
    kNoFunction = 38,
    kNotEmpty = 39,
    kLoop = 40,
    kNoData = 61,
    kBadText = 84,
    kStale = 116,
    kNotSupported = 45  // the number of macOS, which its driver lets through; it makes another error of 95
};

struct RequestHeader {
    UINT32 length, request;
    UINT64 unique, node;
    UINT32 user, group, process, padding;
};
struct AnswerHeader {
    UINT32 length;
    int error;  // negative
    UINT64 unique;
};
static_assert(sizeof(RequestHeader) == 40 && sizeof(AnswerHeader) == 16);

struct Attributes {
    UINT64 number, size, blocks, accessed, modified, changed;
    UINT32 accessedNs, modifiedNs, changedNs, mode, links, user, group, device, blockSize, flags;
};
struct AttributesAnswer {
    UINT64 valid;  // seconds
    UINT32 validNs, padding;
    Attributes attributes;
};
struct Entry {
    UINT64 node, generation, entryValid, attributesValid;
    UINT32 entryValidNs, attributesValidNs;
    Attributes attributes;
};
static_assert(sizeof(Attributes) == 88 && sizeof(AttributesAnswer) == 104 && sizeof(Entry) == 128);

struct InitRequest {
    UINT32 major, minor, readAhead, flags;
};
struct InitAnswer {
    UINT32 major, minor, readAhead, flags;
    UINT16 background, congestion;
    UINT32 mostWritten, timeStep;
    UINT16 mostPages, alignment;
    UINT32 flags2, unused[7];
};
static_assert(sizeof(InitAnswer) == 64);

struct SetAttributesRequest {
    UINT32 valid, padding;
    UINT64 file, size, owner, accessed, modified, changed;
    UINT32 accessedNs, modifiedNs, changedNs, mode, unused, user, group, unused2;
};
static_assert(sizeof(SetAttributesRequest) == 88);
enum Valid : UINT32 {
    kMode = 1,
    kUser = 2,
    kGroup = 4,
    kSize = 8,
    kAccessed = 0x10,
    kModified = 0x20,
    kFile = 0x40,
    kAccessedNow = 0x80,
    kModifiedNow = 0x100
};

// As the new owner, from our kext: nothing is to be changed, it wants to know what the file is like now. The group is
// the number of changes it knows already.
constexpr UINT32 kNobodyNew = 0xFFFF'FFF0;

struct MakeDirectoryRequest {
    UINT32 mode, mask;
};
struct RenameRequest {
    UINT64 directory;
};
struct Rename2Request {
    UINT64 directory;
    UINT32 flags, padding;
};
inline constexpr UINT32 kRenameNoReplace = 1;
struct LinkRequest {
    UINT64 node;
};
struct OpenRequest {
    UINT32 flags, more;
};
struct CreateRequest {
    UINT32 flags, mode, mask, more;
};
enum OpenFlags : UINT32 { kAccessMode = 3, kExclusive = 0x80, kTruncate = 0x200 };
struct OpenAnswer {
    UINT64 file;
    UINT32 flags, padding;
};
struct ReadRequest {  // of a directory too
    UINT64 file, offset;
    UINT32 size, readFlags;
    UINT64 owner;
    UINT32 flags, padding;
};
struct WriteRequest {
    UINT64 file, offset;
    UINT32 size, writeFlags;
    UINT64 owner;
    UINT32 flags, padding;
};
static_assert(sizeof(ReadRequest) == 40 && sizeof(WriteRequest) == 40);
struct WriteAnswer {
    UINT32 size, padding;
};
struct ReleaseRequest {  // has more fields behind the file
    UINT64 file;
};
struct SyncRequest {
    UINT64 file;
    UINT32 flags, padding;
};
inline constexpr UINT32 kSyncAsked = 1;  // by a program, with fsync; macOS sends one without it whenever a file is closed
struct Statistics {
    UINT64 blocks, freeBlocks, availableBlocks, files, freeFiles;
    UINT32 transfer, nameLength, blockSize, padding, spare[6];
};
static_assert(sizeof(Statistics) == 80);
struct SetExtendedRequest {
    UINT32 size, flags;
};
inline constexpr UINT32 kExtendedCreate = 1, kExtendedReplace = 2;
struct GetExtendedRequest {
    UINT32 size, padding;
};
using GetExtendedAnswer = GetExtendedRequest;  // the size, when the request had room for none
struct SeekRequest {
    UINT64 file, offset;
    UINT32 whence, padding;
};
inline constexpr UINT32 kSeekData = 3, kSeekHole = 4;
struct ForgetRequest {
    UINT64 lookups;
};
struct ForgetManyRequest {
    UINT32 count, padding;
};
struct ForgetOne {
    UINT64 node, lookups;
};
struct DirectoryEntry {  // the name follows, filled up to 8 bytes
    UINT64 number, next;
    UINT32 nameLength, type;
};
static_assert(sizeof(DirectoryEntry) == 24);

inline constexpr UINT32 kDirectoryType = 4, kFileType = 8, kLinkType = 10;  // of a mode, 12 bits down

}  // namespace WM::Share::Fuse
