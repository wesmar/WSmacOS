// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "bridges/Clipboard.h"
#include "guest/Commands.h"
#include "resources/resource.h"
#include "support/Journal.h"
#include "support/Text.h"
#include <ShlObj.h>
#include <shellapi.h>
#include <wincodec.h>
#include <wincrypt.h>
#include <wrl/client.h>
#include <algorithm>
#include <filesystem>
#include <format>
#include <iterator>
#include <span>

#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "crypt32.lib")
#pragma comment(lib, "ole32.lib")

namespace WM::Bridges {
namespace {

using Microsoft::WRL::ComPtr;

constexpr wchar_t kClass[] = L"WSmacOS.Clipboard";
constexpr DWORD kPatienceMs = 10'000;           // for an answer
constexpr std::size_t kMostBytes = 64u << 20;  // of a text or a picture; more stays where it was copied
constexpr int kTries = 20;                      // other programs have the clipboard open for a moment
constexpr DWORD kTryMs = 10;
constexpr UINT kSettleMs = 150;  // from the last change of the clipboard
constexpr UINT kMostFiles = 5000;
constexpr int kAtOnceKb = 256 << 10;    // files of macOS up to this come before anybody wants them
constexpr std::uint32_t kTooLarge = 3;  // clipfiles.sh
constexpr std::uint64_t kFolders = 3;   // kept: a program of Windows may still copy out of the ones before

// Nobody is logged in: there is no clipboard yet.
constexpr wchar_t kHelper[] =
    LR"(u=$(stat -f %u /dev/console); [ "$u" -ge 500 ] && [ -x /usr/bin/osascript ] || exit 1; exec launchctl asuser "$u" sudo -u "#$u" /usr/bin/osascript -l JavaScript -e "$1")";

constexpr wchar_t kAsPerson[] = LR"(u=$(stat -f %u /dev/console); [ "$u" -ge 500 ] || exit 1; exec launchctl asuser "$u" sudo -u "#$u" /bin/sh -c "$@")";

const UINT g_png = RegisterClipboardFormatW(L"PNG"), g_effect = RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT);
// What Windows and password managers agreed on for contents that nobody keeps.
const UINT g_exclude = RegisterClipboardFormatW(L"ExcludeClipboardContentFromMonitorProcessing"), g_history = RegisterClipboardFormatW(L"CanIncludeInClipboardHistory"),
           g_cloud = RegisterClipboardFormatW(L"CanUploadToCloudClipboard");

thread_local Clipboard* t_clipboard = nullptr;  // of the thread that hears the window and the hook

class Opened {
public:
    explicit Opened(HWND owner) {
        for (int i = 0; i < kTries && !(m_open = OpenClipboard(owner) != FALSE); ++i) Sleep(kTryMs);
    }
    ~Opened() { if (m_open) CloseClipboard(); }
    Opened(const Opened&) = delete;
    Opened& operator=(const Opened&) = delete;
    explicit operator bool() const noexcept { return m_open; }

private:
    bool m_open = false;
};

// The contents of one format, as long as the clipboard is open.
class Locked {
public:
    explicit Locked(UINT format) : m_memory(GetClipboardData(format)), m_bytes(m_memory ? GlobalLock(m_memory) : nullptr) {}
    ~Locked() { if (m_bytes) GlobalUnlock(m_memory); }
    Locked(const Locked&) = delete;
    Locked& operator=(const Locked&) = delete;
    [[nodiscard]] std::span<const std::byte> bytes() const { return m_bytes ? std::span(static_cast<const std::byte*>(m_bytes), GlobalSize(m_memory)) : std::span<const std::byte>(); }

private:
    HGLOBAL m_memory;
    void* m_bytes;
};

bool Put(UINT format, std::span<const std::byte> bytes) {
    const HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes.size());
    if (!memory) return false;
    std::ranges::copy(bytes, static_cast<std::byte*>(GlobalLock(memory)));
    GlobalUnlock(memory);
    if (SetClipboardData(format, memory)) return true;  // it is the clipboard's now
    GlobalFree(memory);
    return false;
}

ComPtr<IWICImagingFactory> Pictures() {
    ComPtr<IWICImagingFactory> factory;
    (void)CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(factory.GetAddressOf()));
    return factory;
}

// Windows makes a bitmap of every kind of picture that a program has put there.
std::string PngOf(HBITMAP bitmap) {
    const auto factory = Pictures();
    ComPtr<IWICBitmap> picture;
    ComPtr<IWICBitmapSource> pixels;  // PNG has no 32 bits without transparency
    ComPtr<IStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    HGLOBAL memory = nullptr;
    STATSTG facts{};
    if (!factory || !bitmap || FAILED(factory->CreateBitmapFromHBITMAP(bitmap, nullptr, WICBitmapIgnoreAlpha, picture.GetAddressOf())) ||
        FAILED(WICConvertBitmapSource(GUID_WICPixelFormat24bppBGR, picture.Get(), pixels.GetAddressOf())) ||
        FAILED(CreateStreamOnHGlobal(nullptr, TRUE, stream.GetAddressOf())) || FAILED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, encoder.GetAddressOf())) ||
        FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) || FAILED(encoder->CreateNewFrame(frame.GetAddressOf(), nullptr)) || FAILED(frame->Initialize(nullptr)) ||
        FAILED(frame->WriteSource(pixels.Get(), nullptr)) || FAILED(frame->Commit()) || FAILED(encoder->Commit()) || FAILED(stream->Stat(&facts, STATFLAG_NONAME)) ||
        FAILED(GetHGlobalFromStream(stream.Get(), &memory)))
        return {};
    std::string png(static_cast<const char*>(GlobalLock(memory)), static_cast<std::size_t>(facts.cbSize.QuadPart));
    GlobalUnlock(memory);
    return png;
}

// For the programs that do not know the format "PNG": a CF_DIBV5, of which Windows makes the older ones.
std::vector<std::byte> BitmapOf(std::string& png) {
    const auto factory = Pictures();
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICBitmapSource> pixels;
    UINT width = 0, height = 0;
    if (!factory || FAILED(factory->CreateStream(stream.GetAddressOf())) || FAILED(stream->InitializeFromMemory(reinterpret_cast<BYTE*>(png.data()), static_cast<DWORD>(png.size()))) ||
        FAILED(factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, decoder.GetAddressOf())) || FAILED(decoder->GetFrame(0, frame.GetAddressOf())) ||
        FAILED(WICConvertBitmapSource(GUID_WICPixelFormat32bppBGRA, frame.Get(), pixels.GetAddressOf())) || FAILED(pixels->GetSize(&width, &height)) || !width || !height ||
        std::uint64_t{width} * height > std::uint64_t{kMostBytes} * 4)
        return {};
    const UINT row = width * 4, size = row * height;
    BITMAPV5HEADER header{};
    header.bV5Size = sizeof header;
    header.bV5Width = static_cast<LONG>(width);
    header.bV5Height = static_cast<LONG>(height);  // the last row first
    header.bV5Planes = 1;
    header.bV5BitCount = 32;
    header.bV5Compression = BI_BITFIELDS;
    header.bV5SizeImage = size;
    header.bV5RedMask = 0x00FF'0000;
    header.bV5GreenMask = 0x0000'FF00;
    header.bV5BlueMask = 0x0000'00FF;
    header.bV5AlphaMask = 0xFF00'0000;
    header.bV5CSType = LCS_sRGB;
    header.bV5Intent = LCS_GM_IMAGES;
    std::vector<std::byte> bitmap(sizeof header + size), line(row);
    std::ranges::copy(std::as_bytes(std::span(&header, 1)), bitmap.begin());
    if (FAILED(pixels->CopyPixels(nullptr, row, size, reinterpret_cast<BYTE*>(bitmap.data() + sizeof header)))) return {};
    for (UINT top = 0, bottom = height - 1; top < bottom; ++top, --bottom)
        std::swap_ranges(bitmap.begin() + static_cast<std::ptrdiff_t>(sizeof header + std::size_t{top} * row), bitmap.begin() + static_cast<std::ptrdiff_t>(sizeof header + std::size_t{top + 1} * row),
                         bitmap.begin() + static_cast<std::ptrdiff_t>(sizeof header + std::size_t{bottom} * row));
    return bitmap;
}

std::string FromBase64(const std::wstring& text) {
    DWORD size = 0;
    if (text.empty() || !CryptStringToBinaryW(text.data(), static_cast<DWORD>(text.size()), CRYPT_STRING_BASE64, nullptr, &size, nullptr, nullptr)) return {};
    std::string bytes(size, '\0');
    if (!CryptStringToBinaryW(text.data(), static_cast<DWORD>(text.size()), CRYPT_STRING_BASE64, reinterpret_cast<BYTE*>(bytes.data()), &size, nullptr, nullptr)) return {};
    bytes.resize(size);
    return bytes;
}

bool Zero(UINT format) {
    if (!IsClipboardFormatAvailable(format)) return false;
    const Locked value(format);
    return value.bytes().size() >= sizeof(DWORD) && *reinterpret_cast<const DWORD*>(value.bytes().data()) == 0;
}

// Of Windows. Nullopt: another program does not let go of the clipboard.
std::optional<Copied> Take(HWND window) {
    const Opened clipboard(window);
    if (!clipboard) return std::nullopt;
    Copied copied;
    if (IsClipboardFormatAvailable(CF_UNICODETEXT)) {
        const Locked text(CF_UNICODETEXT);
        const auto* begin = reinterpret_cast<const wchar_t*>(text.bytes().data());
        const std::size_t length = begin ? wcsnlen(begin, text.bytes().size() / sizeof(wchar_t)) : 0;
        if (length && length <= kMostBytes) {
            std::wstring& own = copied.text.emplace();
            own.reserve(length);
            for (const wchar_t c : std::wstring_view(begin, length)) {
                if (c == L'\n' && own.ends_with(L'\r')) own.pop_back();  // "\r\n" is one end of a line
                own += c;
            }
        }
    }
    if (IsClipboardFormatAvailable(g_png)) {
        const Locked png(g_png);
        if (png.bytes().size() <= kMostBytes) copied.png.assign(reinterpret_cast<const char*>(png.bytes().data()), png.bytes().size());
    } else if (IsClipboardFormatAvailable(CF_BITMAP)) {
        copied.png = PngOf(static_cast<HBITMAP>(GetClipboardData(CF_BITMAP)));
        if (copied.png.size() > kMostBytes) copied.png.clear();
    }
    if (IsClipboardFormatAvailable(CF_HDROP))
        if (const auto files = static_cast<HDROP>(GetClipboardData(CF_HDROP)))
            for (UINT i = 0, count = std::min(DragQueryFileW(files, 0xFFFF'FFFF, nullptr, 0), kMostFiles); i < count; ++i) {
                std::wstring file(DragQueryFileW(files, i, nullptr, 0), L'\0');
                if (DragQueryFileW(files, i, file.data(), static_cast<UINT>(file.size() + 1))) copied.files.push_back(std::move(file));
            }
    copied.secret = IsClipboardFormatAvailable(g_exclude) || Zero(g_history);
    return copied;
}

enum class Given { Yes, No, Newer };

// `number`: of the clipboard when macOS was asked. Whatever a program has copied since then is newer, and stays.
Given Give(HWND window, Copied& copied, DWORD number) {
    const auto bitmap = copied.png.empty() ? std::vector<std::byte>() : BitmapOf(copied.png);  // before the clipboard is open
    const Opened clipboard(window);
    if (!clipboard) return Given::No;
    if (GetClipboardSequenceNumber() != number) return Given::Newer;
    if (!EmptyClipboard()) return Given::No;
    if (copied.secret) {
        constexpr DWORD no = 0;
        for (const UINT format : {g_exclude, g_history, g_cloud}) (void)Put(format, std::as_bytes(std::span(&no, 1)));
    }
    if (copied.text) {
        std::wstring text;
        text.reserve(copied.text->size() + 1);
        for (const wchar_t c : *copied.text) {
            if (c == L'\n' && !text.ends_with(L'\r')) text += L'\r';
            text += c;
        }
        (void)Put(CF_UNICODETEXT, std::as_bytes(std::span(text.c_str(), text.size() + 1)));
    }
    if (!bitmap.empty()) (void)Put(CF_DIBV5, bitmap);
    if (!copied.png.empty()) (void)Put(g_png, std::as_bytes(std::span(copied.png)));
    if (!copied.files.empty()) {
        constexpr DWORD copy = DROPEFFECT_COPY;
        SetClipboardData(CF_HDROP, nullptr);  // when somebody asks for them: WM_RENDERFORMAT
        (void)Put(g_effect, std::as_bytes(std::span(&copy, 1)));
    }
    return Given::Yes;
}

bool Here(HWND window) {
    DWORD process = 0;
    GetWindowThreadProcessId(window, &process);
    return process == GetCurrentProcessId();
}

// As WaitForMultipleObjects, and other programs do not wait for this thread meanwhile: they send messages to
// the window that owns the clipboard.
DWORD WaitForAny(std::span<const HANDLE> events, DWORD timeout) {
    for (const ULONGLONG begin = GetTickCount64();;) {
        const ULONGLONG spent = GetTickCount64() - begin;
        const DWORD event = MsgWaitForMultipleObjects(static_cast<DWORD>(events.size()), events.data(), FALSE, spent >= timeout ? 0 : timeout - static_cast<DWORD>(spent), QS_SENDMESSAGE);
        if (event != WAIT_OBJECT_0 + events.size()) return event;
        MSG message;
        PeekMessageW(&message, nullptr, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
    }
}

}  // namespace

Clipboard::~Clipboard() {
    if (m_end) SetEvent(m_end.get());
    if (m_thread.joinable()) m_thread.join();
}

std::filesystem::path Clipboard::Room() { return Journal::Folder().parent_path() / L"Clipboard"; }

Result<> Clipboard::Open() {
    m_end.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!m_end) return Fail(ErrorText(L"CreateEvent", GetLastError()));
    m_thread = std::jthread([this] { Work(); });
    return {};
}

LRESULT CALLBACK Clipboard::Heard(HWND window, UINT message, WPARAM first, LPARAM second) {
    // Copied while our window is in front: a part of the screen, or a choice from the history of Windows. Not read at
    // once: a program that copies through OLE opens the clipboard a second time, and would find it busy.
    if (message == WM_CLIPBOARDUPDATE && t_clipboard && Here(GetForegroundWindow())) SetTimer(window, 1, kSettleMs, nullptr);
    if (message == WM_TIMER) {
        KillTimer(window, 1);
        if (t_clipboard) t_clipboard->ToMac();
    }
    if (message == WM_RENDERFORMAT && first == CF_HDROP && t_clipboard) return t_clipboard->Render(), 0;
    if (message == WM_RENDERALLFORMATS && t_clipboard) {  // this window goes, what is on the clipboard stays
        if (const Opened clipboard(window); clipboard && GetClipboardOwner() == window) t_clipboard->Render();
        return 0;
    }
    return DefWindowProcW(window, message, first, second);
}

void Clipboard::Work() {
    SetThreadDescription(GetCurrentThread(), L"WSmacOS clipboard");
    const bool initialized = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
    const ScopeExit leave([initialized] { if (initialized) CoUninitialize(); });
    WNDCLASSEXW type{.cbSize = sizeof type, .lpfnWndProc = Heard, .hInstance = GetModuleHandleW(nullptr), .lpszClassName = kClass};
    RegisterClassExW(&type);
    m_window = CreateWindowExW(0, kClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, type.hInstance, nullptr);
    if (!m_window) return;
    t_clipboard = this;
    AddClipboardFormatListener(m_window);
    static thread_local bool t_here;
    t_here = Here(GetForegroundWindow());
    const HWINEVENTHOOK hook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, [](HWINEVENTHOOK, DWORD, HWND window, LONG, LONG, DWORD, DWORD) {
        const bool here = Here(window);
        if (here != std::exchange(t_here, here) && t_clipboard) t_clipboard->Turned(here);
    }, 0, 0, WINEVENT_OUTOFCONTEXT);

    for (bool listens = false;;) {
        const HANDLE events[]{m_end.get(), listens ? m_agent.silent() : m_agent.listening(), m_login ? m_login->out().readable() : nullptr};
        const DWORD event = MsgWaitForMultipleObjects(m_login ? 3 : 2, events, FALSE, INFINITE, QS_ALLINPUT);
        if (event == WAIT_OBJECT_0 || event == WAIT_FAILED) break;
        if (event == WAIT_OBJECT_0 + 1) {  // macOS started, or ended
            m_login.reset();
            m_helper.reset();
            m_copier.reset();
            listens = !listens;
            if (listens)
                if (auto login = Guest::Process::Start(m_agent, m_sockets, {.words = {L"/bin/sh", L"-c", Guest::kUntilDesktop + std::wstring(L"echo")}, .environment = {}, .terminal = {}})) m_login.emplace(std::move(*login));
        } else if (m_login && event == WAIT_OBJECT_0 + 2) {
            m_login.reset();
            LoggedIn();
        }
        for (MSG message; PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE);) DispatchMessageW(&message);
    }

    if (hook) UnhookWinEvent(hook);
    RemoveClipboardFormatListener(m_window);
    const bool wanted = GetClipboardOwner() == m_window;  // then they may still be pasted, until macOS starts again
    DestroyWindow(m_window);
    t_clipboard = nullptr;
    std::error_code ignored;
    if (!wanted) std::filesystem::remove_all(m_files.room, ignored);
}

void Clipboard::Turned(bool here) { here ? ToMac() : ToWindows(); }

void Clipboard::LoggedIn() {
    m_ours = 0;
    m_theirs = 0;
    if (Here(GetForegroundWindow())) ToMac();
    else if (!m_helper) (void)Begin();  // it takes a second to start
}

// With the program that has the clipboard, for the log.
void Clipboard::Tell(std::wstring_view what) const {
    if (!m_log || m_login || WaitForSingleObject(m_agent.listening(), 0) != WAIT_OBJECT_0) return;  // nobody is logged in yet
    const HWND open = GetOpenClipboardWindow(), window = open ? open : GetClipboardOwner();
    DWORD id = 0;
    if (window) GetWindowThreadProcessId(window, &id);
    wchar_t path[MAX_PATH]{};
    DWORD size = MAX_PATH;
    const KernelHandle process(id ? OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, id) : nullptr);
    if (process) QueryFullProcessImageNameW(process.get(), 0, path, &size);
    m_log(std::format(L"clipboard: {}; {} {}", what, open ? L"open in" : L"last used by", *path ? std::filesystem::path(path).filename().wstring() : L"an unknown program"));
}

void Clipboard::ToMac() {
    const DWORD number = GetClipboardSequenceNumber();
    // The number changes, too, when a program gets files of macOS that have come only now.
    if (number == m_ours || (m_ours && GetClipboardOwner() == m_window) || m_rendering) return;
    const auto copied = Take(m_window);
    if (!copied) return Tell(L"Windows did not let us read it");
    Json::Array places;
    if (!copied->files.empty() && m_files.offer)
        for (std::wstring& place : m_files.offer(copied->files)) places.emplace_back(std::move(place));
    if (copied->text || !copied->png.empty() || !places.empty()) {
        Json::Object question;
        if (!places.empty()) question[L"files"] = std::move(places);
        if (copied->text) question[L"text"] = *copied->text;
        if (!copied->png.empty()) question[L"png"] = FromUtf8(Base64(copied->png));
        if (copied->secret) question[L"secret"] = true;
        const auto answer = Ask(question);
        if (!answer) return Tell(L"macOS did not take what was copied in Windows");  // the next time, then
        m_theirs = (*answer)[L"count"].UInt().value_or(0);
    }
    m_ours = number;
}

void Clipboard::ToWindows() {
    if (m_rendering) return;
    const DWORD before = GetClipboardSequenceNumber();
    const auto answer = Ask(Json::Object{{L"have", m_theirs}});
    if (!answer) return Tell(L"macOS did not answer");
    const std::uint64_t count = (*answer)[L"count"].UInt().value_or(0);
    if (count == m_theirs) return;
    Copied copied{.text = (*answer)[L"text"].String(), .png = FromBase64((*answer).StringOr(L"png")), .files = {}, .secret = (*answer)[L"secret"].Bool().value_or(false)};
    if (const Json::Value& files = (*answer)[L"files"]; files.IsArray() && !m_files.roomInMac.empty()) {
        m_copied.clear();
        for (const Json::Value& file : files.Items())
            if (const auto path = file.String()) (m_copied += ToUtf8(copied.files.emplace_back(*path))) += '\0';
        if (!m_copied.empty()) Fetch(false);
    }
    if (copied.text || !copied.png.empty() || !copied.files.empty()) {
        const Given given = Give(m_window, copied, before);
        if (given == Given::No) return Tell(L"Windows did not take what was copied in macOS");
        if (given == Given::Newer) Tell(std::format(L"something newer is in Windows, {} after {}", GetClipboardSequenceNumber(), before));
        // Somebody may have copied something else since: the number is of our contents only if they are still ours after it was read.
        const DWORD number = GetClipboardSequenceNumber();
        m_ours = given == Given::Yes && GetClipboardOwner() == m_window ? number : 0;
    } else {
        m_ours = before;  // macOS keeps it until something new is copied in Windows
    }
    m_theirs = count;
}

// Into a folder of its own each time.
void Clipboard::Fetch(bool all) {
    std::error_code ignored;
    if (!all) {
        m_copier.reset();
        ++m_folder;
        if (m_folder > kFolders) std::filesystem::remove_all(m_files.room / std::to_wstring(m_folder - kFolders), ignored);
    }
    std::vector<std::wstring> words{L"/bin/sh", L"-c", kAsPerson, L"sh", FromUtf8(EmbeddedText(IDR_CLIPFILES)), L"clipfiles", std::format(L"{}/{}", m_files.roomInMac, m_folder), std::to_wstring(all ? 0 : kAtOnceKb)};
    auto process = Guest::Process::Start(m_agent, m_sockets, {.words = std::move(words), .environment = {L"PATH=/usr/bin:/bin:/usr/sbin:/sbin"}, .terminal = {}});
    m_copier.reset();
    if (!process) return;
    process->in().Write(m_copied);
    process->in().Finish();
    m_copier.emplace(std::move(*process));
}

// What has come of them.
std::vector<std::wstring> Clipboard::Fetched() {
    std::vector<std::wstring> files;
    std::error_code ignored;
    if (m_folder)
        for (const auto& item : std::filesystem::directory_iterator(m_files.room / std::to_wstring(m_folder), ignored)) files.push_back(item.path().wstring());
    std::ranges::sort(files);
    return files;
}

std::vector<std::wstring> Clipboard::InPlace() const {
    std::vector<std::wstring> files;
    for (std::string_view rest = m_copied; m_files.find && !rest.empty(); rest.remove_prefix(rest.find('\0') + 1)) {
        std::wstring place = m_files.find(FromUtf8(rest.substr(0, rest.find('\0'))));
        if (place.empty()) return {};
        files.push_back(std::move(place));
    }
    return files;
}

// The program that wants them waits meanwhile.
void Clipboard::Render() {
    if (std::exchange(m_rendering, true)) return;
    const ScopeExit done([this] { m_rendering = false; });
    const auto finished = [&]() -> std::optional<std::uint32_t> {
        if (!m_copier) return std::nullopt;
        const HANDLE events[]{m_copier->out().readable(), m_end.get()};
        do
            if (WaitForAny(events, INFINITE) != WAIT_OBJECT_0) return std::nullopt;
        while (m_copier->out().Read());
        const auto code = m_copier->ExitCode();
        return code ? std::optional(*code) : std::nullopt;
    };
    std::vector<std::wstring> files;
    if (!m_copied.empty()) {  // otherwise they are there already
        auto code = finished();
        if (code == kTooLarge) {
            files = InPlace();
            if (files.empty()) Fetch(true), code = finished();
            else code = 0;
        }
        m_copier.reset();
        if (!code) return;  // macOS turned off meanwhile
        m_copied.clear();
        if (*code) Tell(L"some files of macOS could not be read");
    }
    if (files.empty()) files = Fetched();
    std::wstring names;
    for (const std::wstring& file : files) (names += file) += L'\0';
    if (names.empty()) return;
    names += L'\0';
    const DROPFILES head{.pFiles = sizeof head, .fWide = TRUE};
    std::vector<std::byte> list(sizeof head + names.size() * sizeof(wchar_t));
    std::memcpy(list.data(), &head, sizeof head);
    std::memcpy(list.data() + sizeof head, names.data(), names.size() * sizeof(wchar_t));
    (void)Put(CF_HDROP, list);
}

bool Clipboard::Begin() {
    m_heard.clear();
    if (WaitForSingleObject(m_agent.listening(), 0) != WAIT_OBJECT_0) return false;
    auto process = Guest::Process::Start(m_agent, m_sockets, {.words = {L"/bin/sh", L"-c", kHelper, L"sh", FromUtf8(EmbeddedText(IDR_CLIPBOARD))}, .environment = {L"LANG=en_US.UTF-8"}, .terminal = {}});
    if (!process) return false;
    m_helper.emplace(std::move(*process));
    return true;
}

std::optional<Json::Value> Clipboard::Ask(const Json::Object& question) {
    const std::string line = Json::WriteLine(question);
    for (bool fresh = false; !fresh;) {  // that a helper has ended since the last question is only noticed now
        fresh = !m_helper;
        if (fresh && !Begin()) return std::nullopt;
        m_helper->in().Write(line);
        if (const auto answer = Line()) {
            if (auto value = Json::Parse(*answer); value && (*value)[L"count"].UInt()) {
                if ((*value)[L"last"].Bool().value_or(false)) {
                    m_helper.reset();
                    (void)Begin();  // the next one is ready when it is needed
                }
                return std::move(*value);
            }
        }  // else the helper has ended; osascript writes the value of the last statement then
        m_helper.reset();
    }
    return std::nullopt;
}

std::optional<std::string> Clipboard::Line() {
    const HANDLE events[]{m_end.get(), m_helper->out().readable()};
    for (;;) {
        if (const std::size_t end = m_heard.find('\n'); end != m_heard.npos) {
            std::string line = m_heard.substr(0, end);
            m_heard.erase(0, end + 1);
            return line;
        }
        if (WaitForAny(events, kPatienceMs) != WAIT_OBJECT_0 + 1) return std::nullopt;
        const auto bytes = m_helper->out().Read();
        if (!bytes || m_heard.size() > 3 * kMostBytes) return std::nullopt;
        m_heard += *bytes;
    }
}

}  // namespace WM::Bridges
