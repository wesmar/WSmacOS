// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "setup/BootDisk.h"
#include "bluetooth/Scanner.h"
#include "boot/KernelCollection.h"
#include "boot/KernelPatches.h"
#include "boot/StartFile.h"
#include "boot/StartWriter.h"
#include "image/FatDisk.h"
#include "support/Journal.h"
#include "support/Json.h"
#include "support/Text.h"
#include "vmm/Computer.h"
#include "vmm/Store.h"
#include <Windows.h>
#include <objbase.h>
#include <algorithm>
#include <charconv>
#include <fstream>
#include <iterator>
#include <optional>

namespace WM::Setup {
namespace {

using Bytes = std::vector<std::uint8_t>;
using Boot::Report;

constexpr std::uint64_t kMostFailures = 3;

// In the order in which one needs the other.
constexpr const wchar_t* kKexts[]{L"Lilu", L"MacHyperVSupportMonterey", L"VirtualSMC", L"Graft", L"ReimsGraphics", L"RgfxGate"};
constexpr const wchar_t* kTables[]{L"SSDT-HV-VMBUS.aml", L"SSDT-HV-DEV.aml", L"SSDT-HV-PLUG.aml"};

Bytes ReadBytes(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    Bytes bytes(in ? static_cast<std::size_t>(in.tellg()) : 0);
    in.seekg(0);
    in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return in ? bytes : Bytes{};
}

Bytes FromHex(std::string_view text) {
    Bytes bytes;
    for (; text.size() >= 2; text.remove_prefix(2)) {
        std::uint8_t byte = 0;
        if (std::from_chars(text.data(), text.data() + 2, byte, 16).ptr != text.data() + 2) return {};
        bytes.push_back(byte);
    }
    return bytes;
}

std::string ToHex(std::span<const std::uint8_t> bytes) {
    std::string text;
    for (const std::uint8_t byte : bytes) text += std::format("{:02x}", byte);
    return text;
}

std::uint64_t ThisProgram() {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    GetFileAttributesExW(ModulePath().c_str(), GetFileExInfoStandard, &data);
    return static_cast<std::uint64_t>(data.ftLastWriteTime.dwHighDateTime) << 32 | data.ftLastWriteTime.dwLowDateTime;
}

Bytes Loader() {
    const HRSRC found = FindResourceW(nullptr, MAKEINTRESOURCEW(IDR_LOADER), RT_RCDATA);
    const HGLOBAL loaded = found ? LoadResource(nullptr, found) : nullptr;
    const auto* bytes = loaded ? static_cast<const std::uint8_t*>(LockResource(loaded)) : nullptr;
    return bytes ? Bytes(bytes, bytes + SizeofResource(nullptr, found)) : Bytes{};
}

std::optional<Report> ReportOn(const std::filesystem::path& disk) {
    Report report;
    const auto file = Image::ReadableFile::Open(disk);
    if (!file || !(*file)->Read(Report::kPlace, {reinterpret_cast<std::uint8_t*>(&report), sizeof(report)}) || report.mark != Report::kMark)
        return std::nullopt;
    report.usualBytes = std::min<std::uint32_t>(report.usualBytes, sizeof(report.usual));
    report.nextBytes = std::min<std::uint32_t>(report.nextBytes, sizeof(report.next));
    report.reason[sizeof(report.reason) - 1] = 0;
    return report;
}

}  // namespace

BootDisk::BootDisk(Machine machine, Identity identity)
    : m_machine(std::move(machine)), m_identity(std::move(identity)), m_tree(Vmm::BootFiles(m_machine.folder)) {
    const Vmm::Files files(m_machine.folder);
    m_disk = files.bootDisk;
    m_state = files.start;
}

BootDisk::State BootDisk::Load() const {
    const Bytes text = ReadBytes(m_state);
    const auto all = Json::Parse({reinterpret_cast<const char*>(text.data()), text.size()});
    if (!all || !all->IsObject()) return {};
    return {
        ToUtf8(all->StringOr(L"usual")), ToUtf8(all->StringOr(Vmm::kVersion)), (*all)[L"program"].UInt().value_or(0), (*all)[L"failures"].UInt().value_or(0),
        (*all)[L"trying"].Bool().value_or(false)};
}

Result<> BootDisk::Save(const State& state) const {
    std::ofstream out(m_state, std::ios::binary);
    out << Json::Write(
        Json::Object{
            {L"usual", FromUtf8(state.usual)},
            {Vmm::kVersion, FromUtf8(state.version)},
            {L"program", state.program},
            {L"failures", state.failures},
            {L"trying", state.trying}});
    return out.flush() ? Result<>{} : Fail(ErrorText(m_state.wstring(), GetLastError()));
}

// One more attempt to start macOS begins.
void BootDisk::Try(State& state) {
    if (const std::uint64_t program = ThisProgram(); state.program != program) {
        state.program = program;
        state.failures = 0;
    }
    if (state.trying) ++state.failures;
    state.trying = true;
    m_talks = state.failures > 0;
    m_bluetooth = false;
}

Result<> BootDisk::Make(bool recovery) {
    const std::scoped_lock guard(m_lock);
    State state = Load();
    const auto report = ReportOn(m_disk);
    const auto wanted = recovery ? Report::kRecovery : report ? report->wanted : Report::kNothing;
    if (report && report->wanted != Report::kNothing) {  // that was no failure
        state.usual = ToHex({report->usual, report->usualBytes});
        state.trying = false;
    }
    Try(state);

    const Bytes usual = FromHex(state.usual);
    auto what = wanted == Report::kRecovery
                    ? FindRecovery(m_machine.system, usual)
                    : FindSystem(m_machine.system, wanted == Report::kNext ? std::span<const std::uint8_t>(report->next, report->nextBytes) : usual);
    // Between the parts of an installation only the NVRAM knows what comes next.
    if (!what && wanted != Report::kNothing) return Fail(what.error());
    if (what && !what->version.empty()) state.version = what->version;
    m_bluetooth = wanted == Report::kNothing && !m_talks && Vmm::Store::Load().bluetooth() && Bt::Scanner::AdapterAddress();
    if (auto written = what ? Write(std::move(*what), usual, wanted == Report::kRecovery || wanted == Report::kNext) : WriteQuestion(); !written)
        return written;
    return Save(state);
}

Result<> BootDisk::MakeForInstallation(const std::filesystem::path& image) {
    const std::scoped_lock guard(m_lock);
    State state = Load();
    Try(state);
    auto what = OpenRecovery(image);
    if (!what) return Fail(what.error());
    if (auto written = Write(std::move(*what), {}, true); !written) return written;
    return Save(state);
}

bool BootDisk::talks() const {
    const std::scoped_lock guard(m_lock);
    return m_talks;
}

bool BootDisk::bluetooth() const {
    const std::scoped_lock guard(m_lock);
    return m_bluetooth;
}

bool BootDisk::uncertain() const {
    const std::scoped_lock guard(m_lock);
    return Load().failures < kMostFailures;
}

void BootDisk::Greeted() {
    const std::scoped_lock guard(m_lock);
    State state = Load();
    state.failures = 0;
    state.trying = false;
    (void)Save(state);
}

bool BootDisk::asked() const {
    const auto report = ReportOn(m_disk);
    return report && report->wanted != Report::kNothing;
}

std::wstring BootDisk::trouble() const {
    const auto report = ReportOn(m_disk);
    return report && report->wanted == Report::kNothing ? FromUtf8(report->reason) : std::wstring();
}

Result<> BootDisk::Write(Bootable&& what, std::span<const std::uint8_t> usual, bool once) const {
    std::vector<Boot::Kext> kexts;
    for (const wchar_t* name : kKexts) {
        const std::filesystem::path bundle = m_tree / L"Kexts" / (std::wstring(name) + L".kext") / L"Contents";
        const Bytes information = ReadBytes(bundle / L"Info.plist");
        kexts.push_back({ToUtf8(name), ReadBytes(bundle / L"MacOS" / name), std::string(information.begin(), information.end())});
        if (kexts.back().program.empty() || information.empty()) return Fail(ErrorText(bundle.wstring(), ERROR_FILE_NOT_FOUND));
    }
    const auto missing = Boot::FitToHyperV(what.kernel, m_machine.processors, Vmm::CacheLeaf());
    if (!missing) return Fail(missing.error());
    if (!missing->empty()) Journal::Write(L"start: this kernel does without" + FromUtf8(*missing));
    const auto collection = Boot::AddKexts(what.kernel, kexts);
    if (!collection) return Fail(collection.error());

    std::vector<Bytes> tables;
    for (const wchar_t* name : kTables) {
        tables.push_back(ReadBytes(m_tree / L"ACPI" / name));
        if (tables.back().empty()) return Fail(ErrorText((m_tree / L"ACPI" / name).wstring(), ERROR_FILE_NOT_FOUND));
    }
    constexpr std::uint32_t kProtection = 3;  // unsigned kexts, and a kernel that Apple did not make so; csrutil may change it
    // vti: a busy Windows may keep one processor of macOS from running while the others wait for its lock. The kernel gives
    // up after 0.5 s << 6 in a virtual machine, unless told otherwise.
    Boot::StartSettings settings{
        .commandLine = "keepsyms=1 launchd_shutdown_report_timeout=600 vti=9",
        .volume = what.volume,
        .group = what.group,
        .snapshot = what.snapshot,
        .memory = std::uint64_t{m_machine.memoryMb} << 20,
        .processors = m_machine.processors,
        .protection = kProtection,
        .base = what.base,
        .mac = {.serial = ToUtf8(m_identity.serial), .boardSerial = ToUtf8(m_identity.board)},
        .tables = {tables.begin(), tables.end()},
        .rootHash = what.rootHash,
        .manifest = what.manifest,
        .usual = Boot::Checksum(usual.data(), usual.size()),
        .once = once,
        .bluetooth = m_bluetooth,
        .diskBytes = what.imageBytes,
        .diskPlace = what.disk};
    if (m_talks) settings.commandLine.insert(0, "serial=3 ");
    if (m_bluetooth) settings.commandLine += " bt-transport-override=10";  // a virtual machine has none otherwise
    if (!what.arguments.empty()) settings.commandLine += " " + what.arguments;
    for (const Image::Piece& piece : what.pieces) settings.diskPieces.push_back({piece.at, piece.size});
    GUID identity{};
    if (FAILED(IIDFromString((L"{" + m_identity.uuid + L"}").c_str(), &identity))) return Fail(ErrorText(m_identity.uuid, ERROR_INVALID_DATA));
    std::memcpy(settings.mac.identity.data(), &identity, sizeof(identity));
    for (std::size_t i = 0; i < settings.mac.network.size() && i * 3 + 1 < m_identity.mac.size(); ++i)
        settings.mac.network[i] = static_cast<std::uint8_t>(std::wcstoul(m_identity.mac.substr(i * 3, 2).c_str(), nullptr, 16));
    auto start = Boot::WriteStartFile(*collection, settings);
    if (!start) return Fail(start.error());

    std::vector<Image::DiskFile> files{{"EFI/BOOT/BOOTx64.efi", Loader()}, {"EFI/WSBoot/start.bin", std::move(*start)}};
    if (!what.image.empty()) files.push_back({"EFI/WSBoot/disk.dmg", what.image});
    return Image::WriteFatDisk(m_disk, "WSMACOS", Report::kBootDisk, files);
}

// The boot loader alone: it reports what macOS wants to start, and restarts.
Result<> BootDisk::WriteQuestion() const {
    const std::vector<Image::DiskFile> files{{"EFI/BOOT/BOOTx64.efi", Loader()}};
    return Image::WriteFatDisk(m_disk, "WSMACOS", Report::kBootDisk, files);
}

}  // namespace WM::Setup
