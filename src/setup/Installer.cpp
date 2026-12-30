// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "setup/Installer.h"
#include "image/AppleServers.h"
#include "image/InstallerPackage.h"
#include "setup/BootDisk.h"
#include "setup/Disks.h"
#include "setup/Keyboard.h"
#include "support/Config.h"
#include "support/Handle.h"
#include "support/Text.h"
#include "vmm/Machine.h"
#include "vmm/Store.h"
#include <icu.h>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cwctype>
#include <format>
#include <fstream>
#include <mutex>
#include <optional>

#pragma comment(lib, "icu.lib")

namespace WM::Setup {
namespace {

using Vmm::Files;

// Where each stage begins, as a part of the whole. Loading 19 GB takes about as long as the rest.
constexpr double kStarts[]{0, 0.45, 0.46, 0.60, 0.98, 1};
constexpr std::uint64_t kInstalled = 45ull << 30;  // what macOS takes of the drive when it is ready
constexpr wchar_t kApplication[] = L"Application.tar";
constexpr wchar_t kShared[] = L"/Volumes/My Shared Files/";

// Ends the installation from both sides: when the user asks, and when the script inside has failed.
class Ending {
public:
    explicit Ending(const Vmm::Requests& requests) : m_event(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {
        const HANDLE asked[]{requests.turnOff, requests.cut};
        for (std::size_t i = 0; i < std::size(asked); ++i)
            if (asked[i])
                RegisterWaitForSingleObject(
                    &m_waits[i], asked[i], [](void* context, BOOLEAN) { static_cast<Ending*>(context)->End(); }, this, INFINITE, WT_EXECUTEONLYONCE);
    }
    ~Ending() {
        for (const HANDLE wait : m_waits)
            if (wait) (void)UnregisterWaitEx(wait, INVALID_HANDLE_VALUE);
    }
    Ending(const Ending&) = delete;
    Ending& operator=(const Ending&) = delete;

    void End() {
        m_source.request_stop();
        SetEvent(m_event.get());
    }
    [[nodiscard]] HANDLE event() const noexcept { return m_event.get(); }
    [[nodiscard]] std::stop_token token() const { return m_source.get_token(); }

private:
    KernelHandle m_event;
    std::stop_source m_source;
    std::array<HANDLE, 2> m_waits{};
};

std::string Quoted(std::string_view value) {
    std::string out = "'";
    for (const char c : value) c == '\'' ? out += "'\\''" : out += c;
    return out + "'\n";
}

std::string Quoted(std::wstring_view value) { return Quoted(ToUtf8(value)); }

// The first language of Windows, "pl-PL".
std::wstring WindowsLanguage() {
    ULONG count = 0, size = 0;
    if (!GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &count, nullptr, &size) || size < 2) return {};
    std::wstring names(size, L'\0');
    if (!GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &count, names.data(), &size)) return {};
    return names.c_str();
}

// The language and the locale of the new macOS, as macOS writes them: the language of WSmacOS when the person
// picked one, else that of Windows, with the region of Windows.
std::pair<std::wstring, std::wstring> Language() {
    wchar_t name[LOCALE_NAME_MAX_LENGTH]{}, region[8]{};
    if (const LANGID picked = Text::Automatic() ? LANGID{0} : Text::SystemLanguage())
        LCIDToLocaleName(MAKELCID(picked, SORT_DEFAULT), name, static_cast<int>(std::size(name)), 0);
    std::wstring language = *name ? name : WindowsLanguage();
    if (language.empty()) language = L"en-US";
    std::wstring locale = language;
    std::ranges::replace(locale, L'-', L'_');
    // Region: "en_US@rg=plzzzz" is American English with the units, the calendar and the money of Poland.
    if (GetUserDefaultGeoName(region, static_cast<int>(std::size(region))) == 3 && !locale.ends_with(region))
        locale += std::format(L"@rg={}{}zzzz", static_cast<wchar_t>(std::towlower(region[0])), static_cast<wchar_t>(std::towlower(region[1])));
    if (language.starts_with(L"zh-") && !language.starts_with(L"zh-Han"))
        language.insert(2, language == L"zh-TW" || language == L"zh-HK" || language == L"zh-MO" ? L"-Hant" : L"-Hans");
    return {std::move(language), std::move(locale)};
}

// The time zone of Windows as macOS names it.
std::wstring TimeZone() {
    UChar zone[64]{};
    UErrorCode error = U_ZERO_ERROR;
    const std::int32_t length = ucal_getDefaultTimeZone(zone, static_cast<std::int32_t>(std::size(zone)), &error);
    return U_SUCCESS(error) ? std::wstring(reinterpret_cast<const wchar_t*>(zone), static_cast<std::size_t>(length)) : std::wstring();
}

// The password as macOS keeps it for the automatic login, in /etc/kcpassword: with at least one zero behind it, in
// blocks of 12 bytes, each byte changed by a key that everybody knows.
std::string LoginPassword(std::wstring_view password) {
    constexpr std::array<std::uint8_t, 11> kKey{0x7D, 0x89, 0x52, 0x23, 0xD2, 0xBC, 0xDD, 0xEA, 0xA3, 0xB9, 0x1F};
    std::string bytes = ToUtf8(password);
    bytes.resize((bytes.size() / 12 + 1) * 12);
    for (std::size_t i = 0; i < bytes.size(); ++i) bytes[i] = static_cast<char>(static_cast<std::uint8_t>(bytes[i]) ^ kKey[i % kKey.size()]);
    return bytes;
}

std::string Script(const Wanted& wanted, const Files& files) {
    const auto [language, locale] = Language();
    const InputSources keyboard = KeyboardLayouts();
    return "FILES=" + Quoted(kShared + files.setup.filename().wstring()) + "DISK=" + Quoted(std::to_wstring(wanted.diskBytes)) + "NAME=" + Quoted(wanted.user) +
           "FULLNAME=" + Quoted(wanted.fullName.empty() ? wanted.user : wanted.fullName) + "PASSWORD=" + Quoted(wanted.password) +
           "LOGIN=" + (wanted.autoLogin ? Base64(LoginPassword(wanted.password)) : std::string()) + "\nKEYBOARD=" + std::to_string(KeyboardShape()) +
           "\nLANGUAGE=" + Quoted(language) + "LOCALE=" + Quoted(locale) + "ZONE=" + Quoted(TimeZone()) + "LAYOUTS=" + Quoted(keyboard.enabled) +
           "LAYOUT=" + Quoted(keyboard.selected) + EmbeddedText(IDR_SETUP);
}

// What the script in macOS reports, made into progress.
class Reporter {
public:
    Reporter(const ProgressFn& progress, const LogFn& log) : m_progress(progress), m_log(log) {}

    void Tell(Stage stage, double part, std::wstring detail = {}) const {
        const auto at = static_cast<std::size_t>(stage);
        if (m_progress) m_progress({stage, kStarts[at] + (kStarts[at + 1] - kStarts[at]) * std::clamp(part, 0.0, 1.0), std::move(detail)});
    }
    void Say(std::wstring line) const { if (m_log) m_log(std::move(line)); }

    // True when nothing more is to come: the script failed.
    bool Hear(std::string_view line) {
        const auto value = [&](std::string_view key) -> std::optional<std::string_view> {
            return line.starts_with(key) ? std::optional(line.substr(key.size())) : std::nullopt;
        };
        if (const auto stage = value("@stage ")) {
            m_stage = *stage == "disk" ? Stage::Disks : *stage == "prepare" ? Stage::Prepare : *stage == "install" ? Stage::Install : Stage::Finish;
            if (m_stage != Stage::Install) Tell(m_stage, m_stage == Stage::Disks ? 1 : 0);  // Install comes again after each restart
        } else if (const auto minutes = value("@minutes ")) {
            const int left = std::atoi(std::string(*minutes).c_str());
            m_longest = std::max(m_longest, left);
            Tell(Stage::Install, 1 - static_cast<double>(left) / std::max(m_longest, 1), Text::Format(IDS_SETUP_MINUTES, std::max(left, 1)));
        } else if (const auto percent = value("Preparing: ")) {
            const double part = std::atof(std::string(*percent).c_str()) / 100;
            if (part >= 1) m_prepared = true;
            TellPrepared(part);
        } else if (const auto moved = value("@moved ")) {
            // The package comes to the disk and is read back; in bytes that is 2.3 packages with Tahoe.
            if (m_package) TellPrepared(std::min(std::strtod(std::string(*moved).c_str(), nullptr) / 2.3 / static_cast<double>(m_package), 0.99));
        } else if (value("@done")) {
            m_done = true;
            Tell(Stage::Finish, 1);
        } else if (const auto why = value("@failed ")) {
            m_failure = FromUtf8(*why);
            return true;
        } else Say(L"macOS: " + FromUtf8(line));
        return false;
    }
    void SetPackage(std::uint64_t bytes) noexcept { m_package = bytes; }
    // The disk for macOS has its installer now, and Recovery is of no more use.
    [[nodiscard]] bool prepared() const noexcept { return m_prepared; }
    [[nodiscard]] bool done() const noexcept { return m_done; }
    [[nodiscard]] const std::wstring& failure() const noexcept { return m_failure; }

private:
    // Two measures of the same work, Apple's and that of the disk: what is further counts.
    void TellPrepared(double part) {
        if (m_stage != Stage::Prepare || part < m_part) return;
        m_part = part;
        Tell(Stage::Prepare, part);
    }

    const ProgressFn& m_progress;
    const LogFn& m_log;
    Stage m_stage = Stage::Disks;
    std::uint64_t m_package = 0;  // bytes
    double m_part = 0;
    int m_longest = 0;
    std::atomic<bool> m_prepared = false, m_done = false;  // the machine asks from another thread
    std::wstring m_failure;
};

Result<> Load(const Files& files, const Reporter& reporter, std::stop_token stop) {
    const auto recovery = Image::FindRecovery(stop);
    if (!recovery) return Fail(recovery.error());
    const auto installer = Image::FindInstaller(Config::kSystemVersion, stop);
    if (!installer) return Fail(installer.error());
    reporter.Say(Text::Format(IDS_SETUP_VERSION, installer->version, installer->build, FormatBytes(installer->bytes)));

    // Better said now than after an hour.
    std::error_code error;
    const std::uintmax_t there = std::filesystem::file_size(files.setup / Config::kInstallerPackage, error);
    const std::uint64_t needed = kInstalled + installer->bytes - (error ? 0 : std::min<std::uint64_t>(there, installer->bytes));
    if (const auto space = std::filesystem::space(files.setup, error); !error && space.available < needed)
        return Fail(Text::Format(IDS_SETUP_SPACE, FormatBytes(needed), files.setup.root_name().wstring(), FormatBytes(space.available)));

    std::uint64_t before = 0;
    const auto load = [&](const Image::Source& source, const wchar_t* name) {
        std::uint64_t size = 0;
        const auto loaded = Image::Load(
            source, files.setup / name,
            [&](std::uint64_t done, std::uint64_t total) {
                size = total;
                const double all = static_cast<double>(before + (before ? 0 : installer->bytes) + total);
                reporter.Tell(
                    Stage::Download, static_cast<double>(before + done) / std::max(all, 1.0),
                    Text::Format(IDS_SETUP_LOADED, FormatBytes(before + done), FormatBytes(static_cast<std::uint64_t>(all))));
            },
            [&](std::wstring line) { reporter.Say(std::move(line)); }, stop);
        before += size;
        return loaded;
    };
    if (auto loaded = load(*recovery, Config::kRecoveryImage); !loaded) return loaded;
    return load(*installer, Config::kInstallerPackage);
}

Result<> MakeDisks(const Wanted& wanted, const Files& files, const Reporter& reporter) {
    reporter.Tell(Stage::Disks, 0);
    const auto package = Image::InstallerPackage::Open(files.setup / Config::kInstallerPackage);
    if (!package) return Fail(package.error());
    auto tar = package->ApplicationTar([&](std::uint64_t done, std::uint64_t total) {
        reporter.Tell(Stage::Disks, static_cast<double>(done) / static_cast<double>(std::max<std::uint64_t>(total, 1)));
    });
    if (!tar) return Fail(tar.error());
    Image::FinishTar(*tar);
    std::ofstream out(files.setup / kApplication, std::ios::binary);
    out.write(reinterpret_cast<const char*>(tar->data()), static_cast<std::streamsize>(tar->size()));
    if (!out.flush()) return Fail(ErrorText(kApplication, GetLastError()));

    // What an attempt before left there is of no use.
    std::error_code ignored;
    std::filesystem::remove(files.newDisk, ignored);
    std::filesystem::remove(files.uefi, ignored);
    std::filesystem::remove(files.start, ignored);
    return MakeSystemDisk(files.newDisk, wanted.diskBytes);
}

}  // namespace

std::wstring NameOf(Stage stage) { return Text::Get(IDS_SETUP_LOADING + static_cast<UINT>(stage)); }

std::wstring UserName(std::wstring_view name) {
    // Accents go: a letter comes apart into itself and its accent.
    std::wstring apart(name.size() * 4 + 1, L'\0');
    apart.resize(
        static_cast<std::size_t>(
            std::max(NormalizeString(NormalizationD, name.data(), static_cast<int>(name.size()), apart.data(), static_cast<int>(apart.size())), 0)));
    std::wstring out;
    for (wchar_t c : apart) {
        if (c == L'ł' || c == L'Ł') c = L'l';
        if (c < 128 && std::isalnum(static_cast<unsigned char>(c))) out += static_cast<wchar_t>(std::tolower(static_cast<unsigned char>(c)));
    }
    while (!out.empty() && out.front() <= L'9') out.erase(0, 1);
    return out == L"root" || out == L"shared" || out == L"guest" ? std::wstring() : out;
}

Result<> Install(const Wanted& wanted, const Vmm::Requests& requests, const ProgressFn& progress, const LogFn& log) {
    const Files files(wanted.folder);
    std::error_code error;
    std::filesystem::create_directories(files.setup, error);
    if (error) return Fail(ErrorText(files.setup.wstring(), static_cast<unsigned long>(error.value())));
    if (wanted.user != UserName(wanted.user) || wanted.user.empty() || wanted.password.size() < kShortestPassword) return Fail(Text::Get(IDS_SETUP_USER));

    // Windows would fall asleep over it.
    SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED);
    const ScopeExit asleep([] { SetThreadExecutionState(ES_CONTINUOUS); });
    Ending ending(requests);
    Reporter reporter(progress, log);
    auto identity = Identity::Of(files.identity);
    if (!identity) return Fail(identity.error());
    for (const auto& [name, value] : wanted.numbers)
        if (!identity->Put(name, value)) return Fail(Text::Format(IDS_NUMBERS_BAD, value));
    if (!wanted.numbers.empty())
        if (auto saved = identity->Save(files.identity); !saved) return saved;
    if (auto loaded = Load(files, reporter, ending.token()); !loaded) return loaded;
    reporter.SetPackage(std::filesystem::file_size(files.setup / Config::kInstallerPackage, error));
    if (auto made = MakeDisks(wanted, files, reporter); !made) return made;
    BootDisk start({wanted.folder, files.newDisk, wanted.memoryMb, wanted.processors}, *identity);
    if (auto made = start.MakeForInstallation(files.setup / Config::kRecoveryImage); !made) return made;

    Vmm::Settings settings;
    settings.disks = {files.bootDisk.wstring(), files.newDisk.wstring()};
    settings.memoryMb = wanted.memoryMb;
    settings.processors = wanted.processors;
    settings.library = wanted.library.wstring();
    settings.card = wanted.card;
    settings.window = wanted.window;
    settings.guestState = files.uefi.wstring();
    settings.mac = identity->mac;
    settings.shared.folders = {{files.setup.wstring(), true}};
    settings.script = Script(wanted, files);
    settings.scriptAlways = true;
    settings.heard = [&](std::string_view line) { if (reporter.Hear(line)) ending.End(); };
    settings.asked = [&] { return start.asked(); };
    settings.restarting = [&] { return reporter.prepared() ? start.Make() : start.MakeForInstallation(files.setup / Config::kRecoveryImage); };
    settings.trouble = [&] { return start.trouble(); };
    settings.uncertain = [&] { return start.uncertain(); };
    settings.talks = [&] { return start.talks(); };
    settings.greeted = [&] { start.Greeted(); };
    settings.installing = true;
    settings.ask = wanted.ask;
    const auto outcome = Vmm::Run(settings, {.cut = ending.event()}, log);
    // Half of a macOS helps nobody, and it is large.
    if (!reporter.done() && !wanted.keepFiles) std::filesystem::remove(files.newDisk, error);
    if (!outcome) return Fail(outcome.error());
    if (!reporter.failure().empty()) return Fail(Text::Format(IDS_SETUP_FAILED, reporter.failure()));
    if (!reporter.done()) return Fail(Text::Get(outcome->end == Vmm::Outcome::End::Guest ? IDS_SETUP_ENDED : IDS_CANCELED));

    (void)ShrinkSystemDisk(files.newDisk);  // the installer unpacked itself on it: about half of the file
    std::filesystem::rename(files.newDisk, files.systemDisk, error);
    if (error) return Fail(ErrorText(files.systemDisk.wstring(), static_cast<unsigned long>(error.value())));
    if (!wanted.keepFiles) std::filesystem::remove_all(files.setup, error);
    return {};
}

}  // namespace WM::Setup
