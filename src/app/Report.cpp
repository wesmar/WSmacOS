// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "app/Report.h"
#include "guest/Remote.h"
#include "resources/resource.h"
#include "setup/Identity.h"
#include "support/Config.h"
#include "support/Handle.h"
#include "support/Journal.h"
#include "support/Redactor.h"
#include "support/Sha256.h"
#include "support/Text.h"
#include "vmm/Capabilities.h"
#include "vmm/Computer.h"
#include "vmm/MachineProcess.h"
#include "vmm/Store.h"
#include <Windows.h>
#include <ShlObj.h>
#include <winevt.h>
#include <algorithm>
#include <condition_variable>
#include <format>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <thread>

#pragma comment(lib, "wevtapi.lib")

namespace WM::Cli {
namespace {

namespace fs = std::filesystem;
using EventHandle = Unique<traits::NullIsInvalid<EVT_HANDLE, [](EVT_HANDLE h) noexcept { EvtClose(h); }>>;

constexpr auto kPatience = std::chrono::seconds(30);  // for macOS, which may be what hangs
constexpr std::size_t kGuid = 36;

std::string ReadAll(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

// The numbers of our machines, from the logs: Windows also tells of others, which are nobody's business here.
std::set<std::string> OurMachines(const std::string& logs) {
    constexpr std::string_view kBefore = "Virtual machine ";
    std::set<std::string> machines;
    for (std::size_t at = 0; (at = logs.find(kBefore, at)) != std::string::npos;) {
        at += kBefore.size();
        machines.insert(logs.substr(at, kGuid));
    }
    return machines;
}

std::string Between(const std::string& text, std::string_view begin, std::string_view end) {
    const std::size_t from = text.find(begin), to = text.find(end, from);
    return from == text.npos || to == text.npos ? std::string() : text.substr(from + begin.size(), to - from - begin.size());
}

std::string Xml(EVT_HANDLE event) {
    DWORD bytes = 0, count = 0;
    EvtRender(nullptr, event, EvtRenderEventXml, 0, nullptr, &bytes, &count);
    std::wstring text(bytes / sizeof(wchar_t), L'\0');
    if (!EvtRender(nullptr, event, EvtRenderEventXml, bytes, text.data(), &bytes, &count)) return {};
    std::string line = ToUtf8(text.c_str());
    std::ranges::replace_if(line, [](char c) { return c == '\r' || c == '\n'; }, ' ');
    return line;
}

// As Windows keeps them, which is the same in every language.
std::string Events(const std::set<std::string>& machines) {
    struct Source { const wchar_t *channel, *query; bool ours; const char* about; };  // `ours`: only what tells of our machines
    constexpr const wchar_t* kTroubles = L"*[System[(Level=1 or Level=2 or Level=3) and TimeCreated[timediff(@SystemTime) <= 259200000]]]";
    static constexpr Source kSources[]{
        {L"Microsoft-Windows-Hyper-V-Compute-Operational", kTroubles, true, nullptr},
        {L"Microsoft-Windows-Hyper-V-Compute-Admin", kTroubles, true, nullptr},
        {L"Microsoft-Windows-Hyper-V-Worker-Admin", kTroubles, true, nullptr},
        {L"Microsoft-Windows-Hyper-V-Hypervisor-Admin", kTroubles, false, nullptr},
        {L"Microsoft-Windows-Host-Network-Service-Admin", kTroubles, false, nullptr},
        {L"Application", L"*[System[(EventID=1000 or EventID=1001 or EventID=1002) and TimeCreated[timediff(@SystemTime) <= 1209600000]]]", false,
         "WSmacOS.exe"},
        {L"System",
         L"*[System[Provider[@Name='Display' or @Name='nvlddmkm' or @Name='amdkmdag' or @Name='amdwddmg' or @Name='igfxn' or @Name='igfxnd' or "
         L"@Name='Microsoft-Windows-WHEA-Logger'] and TimeCreated[timediff(@SystemTime) <= 1209600000]]]",
         false, nullptr}};
    constexpr int kMostRead = 3000, kMostKept = 40, kMostAlike = 4;  // some come by the hundred
    std::string text;
    for (const Source& source : kSources) {
        text += std::format("\r\n== {}\r\n", ToUtf8(source.channel));
        const EventHandle found(EvtQuery(nullptr, source.channel, source.query, EvtQueryChannelPath | EvtQueryReverseDirection));
        if (!found) {
            text += std::format("cannot be read, error {}\r\n", GetLastError());
            continue;
        }
        std::map<std::string, int> alike;
        for (int read = 0, kept = 0; read < kMostRead && kept < kMostKept; ++read) {
            EventHandle event;
            DWORD got = 0;
            if (!EvtNext(found.get(), 1, event.put(), INFINITE, 0, &got) || !got) break;
            const std::string line = Xml(event.get());
            if (source.about && !line.contains(source.about)) continue;
            if (source.ours && std::ranges::none_of(machines, [&](const std::string& id) { return line.contains(id); })) continue;
            if (++alike[Between(line, "<EventID", "</EventID>")] > kMostAlike) continue;
            text += line + "\r\n";
            ++kept;
        }
        for (const auto& [id, count] : alike)
            if (count > kMostAlike) text += std::format("{} times event {}\r\n", count, id.substr(id.rfind('>') + 1));
    }
    return text;
}

// A driver that a virus scanner took away, or a file of another version, shows here.
void AddFiles(std::string& text, const fs::path& folder) {
    std::error_code ignored;
    for (fs::recursive_directory_iterator it(folder, ignored), end; it != end; it.increment(ignored)) {
        if (!it->is_regular_file(ignored)) continue;
        const std::string content = ReadAll(it->path());
        Sha256 hash;
        hash.Update({reinterpret_cast<const std::uint8_t*>(content.data()), content.size()});
        const auto digest = hash.Finish();
        text += std::format("{:>11}  ", content.size());
        for (std::size_t i = 0; i < 8; ++i) text += std::format("{:02x}", digest[i]);
        text += std::format("  {}\r\n", ToUtf8(it->path().lexically_relative(folder).wstring()));
    }
}

std::string Computer(const Vmm::Store& store) {
    std::string text;
    const auto add = [&](std::wstring_view line) { text += ToUtf8(line) + "\r\n"; };
    const auto head = [&](std::string_view title) { text += std::format("\r\n== {}\r\n", title); };
    add(std::format(L"{} {}", Config::kAppTitle, Config::kAppVersion));
    for (const std::wstring& line : Vmm::Facts()) add(line);
    head("What the window shows");
    static constexpr const wchar_t* kLevels[]{L"info", L"good", L"warning", L"error"};
    const Vmm::Examined examined = Vmm::Examine();
    for (const Vmm::Capability& item : examined.capabilities) add(std::format(L"{:<8} {}: {}", kLevels[static_cast<int>(item.level)], item.name, item.detail));
    head("Graphics cards, as the graphics library sees them");
    for (const Gpu::Card& card : examined.cards) {
        std::wstring line = std::format(
            L"{} {} ({}), Vulkan {}{}",
            card.chosen     ? L"*"
            : card.usable() ? L"+"
                            : L"-",
            card.name, card.id, card.vulkan, card.processor ? L", on the processor" : L"");
        for (const std::wstring& lack : card.lacks) line += L"; lacks " + lack;
        add(line);
    }
    head("Windows");
    for (const std::wstring& line : Vmm::Details(store.folder().wstring())) add(line);
    head("The machine");
    add(std::format(
        L"macOS {}, {} MB, {} processors, card {}, {} shared folders, clipboard {}, drive {}, camera {}, microphone {}, location {}, notifications {}, card readers {}, bluetooth {}",
        store.installed() ? store.version() : L"not installed", store.memoryMb(), store.processors(), store.card().empty() ? L"automatic" : store.card(),
        store.folders().size(), store.clipboard() ? L"shared" : L"not shared", store.drive() ? L"on" : L"off", store.camera() ? L"on" : L"off",
        store.microphone() ? L"on" : L"off", store.location() ? L"on" : L"off", store.notices() ? L"on" : L"off", store.cards() ? L"on" : L"off",
        store.bluetooth() ? L"on" : L"off"));
    for (const Vmm::Part& part : store.Parts())
        add(std::format(L"{}: {}", part.path.filename().wstring(), part.present() ? FormatBytes(part.bytes) : L"missing"));
    head("Files of the program");
    AddFiles(text, fs::path(ModulePath()).parent_path());
    return text;
}

// What macOS knows, if it runs and answers.
std::string MacOs() {
    std::string text;
    bool answered = false;
    std::mutex lock;
    std::condition_variable change;
    std::jthread asking([&](std::stop_token over) {
        const auto answer = Guest::RunInMac({.line = Guest::ScriptLine(L"/bin/zsh -c", EmbeddedText(IDR_REPORT), {}), .root = true}, {}, over);
        const std::scoped_lock guard(lock);
        text = answer ? answer->out + answer->error : ToUtf8(answer.error());
        answered = true;
        change.notify_one();
    });
    std::unique_lock guard(lock);
    if (change.wait_for(guard, kPatience, [&] { return answered; })) return text;
    asking.request_stop();
    return "macOS does not answer";
}

// What holds the picture back while it is slow, as a line of the graphics library in the log: the time of the card for each
// picture, and how busy the card and our threads are. Measured before anything else of the report gives them work.
void Pace() {
    constexpr DWORD kSpan = 5000, kAnswer = 3000;  // ms
    const KernelHandle running(OpenMutexW(SYNCHRONIZE, FALSE, Vmm::kRunning)), pace(OpenEventW(EVENT_MODIFY_STATE, FALSE, Vmm::kPaceEvent)),
        paced(OpenEventW(SYNCHRONIZE, FALSE, Vmm::kPacedEvent));
    if (!running || !pace || !paced) return;
    const auto ended = [&](DWORD patience) {
        const DWORD what = WaitForSingleObject(running.get(), patience);
        if (what == WAIT_OBJECT_0 || what == WAIT_ABANDONED) ReleaseMutex(running.get());
        return what != WAIT_TIMEOUT;
    };
    for (const DWORD span : {kSpan, 0ul}) {
        SetEvent(pace.get());
        if (WaitForSingleObject(paced.get(), kAnswer) != WAIT_OBJECT_0 || (span && ended(span))) return;
    }
}

// tar.exe has been a part of Windows since 10 1803 and writes ZIP files too. It gets names without foreign letters
// and works in the folder itself, since it reads its command line in the code page of the user.
Result<> Pack(const fs::path& folder, const wchar_t* zip, const wchar_t* content) {
    wchar_t system[MAX_PATH]{};
    GetSystemDirectoryW(system, MAX_PATH);
    const std::wstring program = std::format(L"{}\\tar.exe", system);
    std::wstring line = std::format(L"\"{}\" -a -c -f {} {}", program, zip, content);
    STARTUPINFOW startup{.cb = sizeof startup};
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, folder.c_str(), &startup, &process))
        return Fail(ErrorText(program, GetLastError()));
    const KernelHandle thread(process.hThread), running(process.hProcess);
    WaitForSingleObject(running.get(), INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(running.get(), &code);
    if (code) return Fail(std::format(L"tar.exe: {}", code));
    return {};
}

}  // namespace

fs::path ReportFolder() { return KnownFolder(FOLDERID_Desktop); }

Result<fs::path> WriteReport(const fs::path& place) {
    constexpr wchar_t kName[] = L"WSmacOS-report", kZip[] = L"WSmacOS-report.zip";
    std::error_code failed;
    const fs::path work = fs::temp_directory_path(failed) / std::format(L"WSmacOS-{}-{}", GetCurrentProcessId(), GetTickCount64()), content = work / kName;
    if (failed || (fs::create_directories(content, failed), failed)) return Fail(ErrorText(work.wstring(), static_cast<unsigned long>(failed.value())));
    const ScopeExit clean([&] { fs::remove_all(work, failed); });

    Redactor redact;
    // They may be those of a real Mac. Identity::Of would make the file when there is none.
    if (const fs::path numbers = Vmm::Files(Vmm::Store::Load().folder()).identity; fs::exists(numbers, failed))
        if (const auto mac = Setup::Identity::Of(numbers))
            for (const std::wstring* const number : {&mac->serial, &mac->board, &mac->uuid}) redact.Add(ToUtf8(*number));
    const auto save = [&](const fs::path& name, std::string_view text) {
        std::ofstream out(content / name, std::ios::binary);
        const std::string safe = redact(text);
        out.write(safe.data(), static_cast<std::streamsize>(safe.size()));
    };
    Pace();
    std::string logs;
    for (const fs::path& file : Journal::Files()) {
        const std::string text = ReadAll(file);
        save(file.filename(), text);
        logs += text;
    }
    // Slow ones at the same time: macOS, the event logs, the drivers.
    std::string events, macos;
    {
        const std::jthread first([&] { events = Events(OurMachines(logs)); }), second([&] { macos = MacOs(); });
        save(L"computer.txt", Computer(Vmm::Store::Load()));
    }
    save(L"events.txt", events);
    save(L"macos.txt", macos);

    if (auto packed = Pack(work, kZip, kName); !packed) return Fail(packed.error());
    SYSTEMTIME now{};
    GetLocalTime(&now);
    const bool named = _wcsicmp(place.extension().c_str(), L".zip") == 0;
    const fs::path target = named ? place
                                  : place / std::format(
                                                L"{}-{:04}{:02}{:02}-{:02}{:02}{:02}.zip", kName, now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute,
                                                now.wSecond);
    if (!MoveFileExW((work / kZip).c_str(), target.c_str(), MOVEFILE_COPY_ALLOWED | MOVEFILE_REPLACE_EXISTING))
        return Fail(ErrorText(target.wstring(), GetLastError()));
    return target;
}

}  // namespace WM::Cli
