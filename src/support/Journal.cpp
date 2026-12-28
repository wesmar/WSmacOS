// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "support/Journal.h"
#include "support/Common.h"
#include "support/Config.h"
#include "support/Handle.h"
#include <ShlObj.h>
#include <Shlwapi.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <format>
#include <fstream>
#include <functional>

#pragma comment(lib, "shlwapi.lib")

namespace WM::Journal {
namespace {

namespace fs = std::filesystem;

constexpr std::size_t kMostRuns = 20, kMostFailed = 3;
constexpr std::uint64_t kMostBytes = 16ull << 20;  // of all files together
constexpr std::string_view kGoodEnd = "Good end";
constexpr int kDeepest = 48;

FileHandle g_file;
ULONGLONG g_begin = 0;
LPTOP_LEVEL_EXCEPTION_FILTER g_before = nullptr;
std::atomic<HANDLE> g_lost = nullptr;

// Each call adds at the end of the file, whoever else writes, and is safe there even when the process falls over.
void Append(std::string_view text) {
    DWORD written = 0;
    WriteFile(g_file.get(), text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
}

// "nvoglv64.dll+0x12345", without memory from the heap, which may be what is broken.
void AppendPlace(std::string_view before, DWORD64 address) {
    void* module = nullptr;
    wchar_t path[MAX_PATH]{};
    RtlPcToFileHeader(reinterpret_cast<void*>(address), &module);
    if (module) GetModuleFileNameW(static_cast<HMODULE>(module), path, MAX_PATH);
    const wchar_t* slash = std::wcsrchr(path, L'\\');
    char name[128]{}, line[256];
    WideCharToMultiByte(CP_UTF8, 0, slash ? slash + 1 : path, -1, name, sizeof name - 1, nullptr, nullptr);
    const auto end = std::format_to_n(line, sizeof line, "{}{}+0x{:X}\r\n", before, name[0] ? name : "?", address - reinterpret_cast<DWORD64>(module));
    Append({line, std::min<std::size_t>(sizeof line, static_cast<std::size_t>(end.size))});
}

// The function that called this one.
void Leave(CONTEXT& context) {
    DWORD64 base = 0, frame = 0;
    void* handler = nullptr;
    if (const auto function = RtlLookupFunctionEntry(context.Rip, &base, nullptr)) {
        RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, context.Rip, function, &context, &handler, &frame, nullptr);
    } else {  // a function that calls none has only its return address on the stack
        context.Rip = *reinterpret_cast<const DWORD64*>(context.Rsp);
        context.Rsp += sizeof(DWORD64);
    }
}

// Windows keeps the drivers of graphics cards in a folder of their own.
bool InDriver(DWORD64 address) {
    void* module = nullptr;
    wchar_t path[MAX_PATH]{};
    RtlPcToFileHeader(reinterpret_cast<void*>(address), &module);
    return module && GetModuleFileNameW(static_cast<HMODULE>(module), path, MAX_PATH) && StrStrIW(path, L"\\DriverStore\\");
}

// Not where the heap may be locked, which everything else needs: then the fault lies in ntdll.
bool OfDriver(const EXCEPTION_POINTERS& what) {
    const DWORD code = what.ExceptionRecord->ExceptionCode;
    if (code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_IN_PAGE_ERROR && code != EXCEPTION_ILLEGAL_INSTRUCTION) return false;
    CONTEXT context = *what.ContextRecord;
    if (InDriver(context.Rip)) return true;
    void *here = nullptr, *ntdll = GetModuleHandleW(L"ntdll.dll");
    RtlPcToFileHeader(reinterpret_cast<void*>(context.Rip), &here);
    if (!here || here == ntdll) return false;
    Leave(context);  // from copying memory, say
    return InDriver(context.Rip);
}

LONG WINAPI OnCrash(EXCEPTION_POINTERS* what) {
    static std::atomic<bool> told = false;
    if (!told.exchange(true)) {
        char line[96];
        const auto end = std::format_to_n(line, sizeof line, "Crash 0x{:08X}, called from:\r\n", what->ExceptionRecord->ExceptionCode);
        Append({line, static_cast<std::size_t>(end.size)});
        CONTEXT context = *what->ContextRecord;
        for (int depth = 0; depth < kDeepest && context.Rip; ++depth) {
            AppendPlace("  ", context.Rip);
            Leave(context);
        }
    }
    if (const HANDLE lost = g_lost; lost && OfDriver(*what)) {
        Append("In the driver of the graphics card: this thread stops, the others go on\r\n");
        SetEvent(lost);
        Sleep(INFINITE);
    }
    return g_before ? g_before(what) : EXCEPTION_CONTINUE_SEARCH;
}

bool EndedWell(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::string tail(static_cast<std::size_t>(std::min<std::uint64_t>(fs::file_size(file), 4096)), '\0');
    in.seekg(-static_cast<std::streamoff>(tail.size()), std::ios::end);
    in.read(tail.data(), static_cast<std::streamsize>(tail.size()));
    return tail.contains(kGoodEnd);
}

void Forget() {
    std::size_t runs = 0, failed = 0;
    std::uint64_t bytes = 0;
    for (const fs::path& file : Files()) {
        std::error_code ignored;
        const std::uint64_t size = fs::file_size(file, ignored);
        const bool usual = runs < kMostRuns && bytes + size <= kMostBytes, special = failed < kMostFailed && !EndedWell(file);
        if (!usual && !special) {
            fs::remove(file, ignored);
            continue;
        }
        ++runs;
        bytes += size;
        failed += special;
    }
}

// The graphics library asks for the handle each time it writes, and is silent after 4 MB. A file or a pipe that somebody
// chose for it stays. What it says last before it ends the process is in the file already.
void ListenToLibrary() {
    const HANDLE error = GetStdHandle(STD_ERROR_HANDLE);
    const DWORD type = error && error != INVALID_HANDLE_VALUE ? GetFileType(error) : FILE_TYPE_UNKNOWN;
    if (type != FILE_TYPE_DISK && type != FILE_TYPE_PIPE) SetStdHandle(STD_ERROR_HANDLE, g_file.get());
}

}  // namespace

fs::path Folder() {
    const fs::path local = KnownFolder(FOLDERID_LocalAppData);
    return local.empty() ? local : local / Config::kAppTitle / L"Logs";
}

std::vector<fs::path> Files() {
    std::vector<fs::path> files;
    std::error_code ignored;
    for (fs::directory_iterator it(Folder(), ignored), end; it != end; it.increment(ignored))
        if (it->path().extension() == L".log") files.push_back(it->path());
    std::ranges::sort(files, std::greater{});  // the names begin with the time
    return files;
}

void Open(std::wstring_view what) {
    const fs::path folder = Folder();
    std::error_code failed;
    if (g_file || folder.empty() || (fs::create_directories(folder, failed), failed)) return;
    Forget();
    SYSTEMTIME now{}, utc{};
    GetLocalTime(&now);
    GetSystemTime(&utc);
    g_begin = GetTickCount64();
    const std::wstring name = std::format(L"{:04}-{:02}-{:02} {:02}.{:02}.{:02} {}.log", now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond, what);
    // Only to append: Windows moves each write to the end then.
    g_file.reset(CreateFileW((folder / name).c_str(), FILE_APPEND_DATA | FILE_READ_ATTRIBUTES | SYNCHRONIZE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_ALWAYS,
                             FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!g_file) return;
    // The library writes the time in UTC, this file the seconds since here.
    Write(std::format(L"{} {} {}, {:02}:{:02}:{:02} UTC", Config::kAppTitle, Config::kAppVersion, what, utc.wHour, utc.wMinute, utc.wSecond));
    g_before = SetUnhandledExceptionFilter(OnCrash);
    ListenToLibrary();
}

void Write(std::wstring_view line) {
    if (g_file) Append(std::format("{:9.3f} {}\r\n", static_cast<double>(GetTickCount64() - g_begin) / 1000, ToUtf8(line)));
}

void Close() { Write(FromUtf8(kGoodEnd)); }

void Survive(HANDLE lost) { g_lost = lost; }

}  // namespace WM::Journal
