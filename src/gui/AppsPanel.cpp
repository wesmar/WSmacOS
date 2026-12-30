// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "gui/AppsPanel.h"
#include "apps/Shortcut.h"
#include "gui/Dialogs.h"
#include "support/Text.h"
#include <ShlObj.h>
#include <wincodec.h>
#include <windowsx.h>
#include <algorithm>
#include <cmath>
#include <format>
#include <tuple>
#include <unordered_set>

#pragma comment(lib, "windowscodecs.lib")

namespace WM::Ui {
namespace fs = std::filesystem;
namespace {

constexpr wchar_t kClass[] = L"WSmacOS.AppsPanel";
enum : UINT {
    WM_APPS_LOADED = WM_APP + 40,  // lParam: AppsPanel::Loaded*
    WM_APPS_MANAGED,               // AppsPanel::Managed*
    WM_APPS_PROGRESS,              // AppsPanel::Progress*
    WM_APPS_FINISHED,              // AppsPanel::Finished*
    WM_APPS_TRUST,                 // sent, const AppsPanel::Trust*; the result: install it
};
constexpr std::size_t kMaxFilter = 40;

// Layout, DIP
constexpr float kPad = 16, kHeaderH = 56, kSearchH = 34, kSectionH = 34, kRowH = 52;
constexpr float kIcon = 32, kAction = 30, kDropH = 64, kCorner = 8;  // kCorner: the main window's cards

// Screen readers' element ids. An app: kAccApp + 4 * a slot from its identifier (the same app keeps
// its id when the list is read again), its buttons +1 open, +2 remove, +3 more.
enum : int { kAccHeading = 1, kAccRefresh, kAccClose, kAccSearch, kAccNote, kAccList, kAccEmpty, kAccDrop, kAccSection = 10 };
constexpr int kAccApp = 0x10000;

template <class T>
void Post(HWND hwnd, UINT message, std::unique_ptr<T> payload) {
    if (PostMessageW(hwnd, message, 0, reinterpret_cast<LPARAM>(payload.get()))) (void)payload.release();
}
template <class T>
std::unique_ptr<T> Take(LPARAM lParam) {
    return std::unique_ptr<T>(reinterpret_cast<T*>(lParam));
}

bool ContainsText(const std::wstring& text, const std::wstring& part) {
    return FindNLSStringEx(LOCALE_NAME_USER_DEFAULT, FIND_FROMSTART | LINGUISTIC_IGNORECASE, text.c_str(), -1, part.c_str(), -1, nullptr,
                           nullptr, nullptr, 0) >= 0;
}

class ComApartment {
public:
    ComApartment() : m_result(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) {}
    ~ComApartment() { if (SUCCEEDED(m_result)) CoUninitialize(); }
    ComApartment(const ComApartment&) = delete;
    ComApartment& operator=(const ComApartment&) = delete;

private:
    HRESULT m_result;
};

// Premultiplied BGRA, `px` square (scaled after the conversion: no dark fringes). Empty when it cannot be read.
std::vector<std::uint8_t> Pixels(IWICImagingFactory* wic, const fs::path& png, int px) {
    const UINT size = static_cast<UINT>(px);
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> converter;
    ComPtr<IWICBitmapScaler> scaler;
    std::vector<std::uint8_t> pixels(std::size_t{size} * size * 4);
    if (FAILED(wic->CreateDecoderFromFilename(png.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, decoder.GetAddressOf())) ||
        FAILED(decoder->GetFrame(0, frame.GetAddressOf())) || FAILED(wic->CreateFormatConverter(converter.GetAddressOf())) ||
        FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)) ||
        FAILED(wic->CreateBitmapScaler(scaler.GetAddressOf())) ||
        FAILED(scaler->Initialize(converter.Get(), size, size, WICBitmapInterpolationModeHighQualityCubic)) ||
        FAILED(scaler->CopyPixels(nullptr, size * 4, static_cast<UINT>(pixels.size()), pixels.data())))
        return {};
    return pixels;
}

UINT NameOf(int section) { return section == 0 ? IDS_APPS_USER : IDS_APPS_BUILTIN; }

}  // namespace

struct AppsPanel::Loaded {
    std::uint64_t generation = 0;
    std::vector<App> apps;
    bool last = false;    // macOS has answered, or will not
    std::wstring failure;
};

struct AppsPanel::Managed {
    AppAction action{};
    Apps::App app;
    Result<> result;
};

struct AppsPanel::Progress {
    Apps::Step step{};
    double part = -1;
};

struct AppsPanel::Finished {
    std::wstring file;
    Result<Apps::Installed> result;
};

struct AppsPanel::Trust {
    std::wstring file, signer;
};

AppsPanel::AppsPanel(const Fonts& fonts, Hooks hooks) : m_fonts(fonts), m_hooks(std::move(hooks)) {}

AppsPanel::~AppsPanel() {
    // The workers end at the stop; what they still post goes to a window that is gone and is freed by Post.
    m_loader.request_stop();
    m_installer.request_stop();
}

HWND AppsPanel::Create(HWND parent, int id) {
    WNDCLASSEXW wc{sizeof wc};
    if (!GetClassInfoExW(GetModuleHandleW(nullptr), kClass, &wc)) {
        wc.style = CS_DBLCLKS;
        wc.lpfnWndProc = Proc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kClass;
        RegisterClassExW(&wc);
    }
    m_parent = parent;
    m_hwnd = CreateWindowExW(0, kClass, Text::Get(IDS_APPS_TITLE).c_str(), WS_CHILD | WS_CLIPSIBLINGS | WS_TABSTOP, 0, 0, 10, 10, parent,
                             reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), this);
    if (!m_hwnd) return nullptr;
    m_access.Attach(m_hwnd, *this);
    // The window runs elevated: the messages of a drop are let through.
    DragAcceptFiles(m_hwnd, TRUE);
    for (const UINT message : {static_cast<UINT>(WM_DROPFILES), static_cast<UINT>(WM_COPYDATA), 0x0049u /* WM_COPYGLOBALDATA */})
        ChangeWindowMessageFilterEx(m_hwnd, message, MSGFLT_ALLOW, nullptr);
    m_iconPx = m_fonts.S(static_cast<int>(kIcon));
    return m_hwnd;
}

LRESULT CALLBACK AppsPanel::Proc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    AppsPanel* self = nullptr;
    if (message == WM_NCCREATE) {
        self = static_cast<AppsPanel*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);
        self->m_hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<AppsPanel*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (message == WM_NCDESTROY) {
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        if (self) self->m_hwnd = nullptr;
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }
    return self ? self->Handle(message, wParam, lParam) : DefWindowProcW(hwnd, message, wParam, lParam);
}

// ---------------------------------------------------------------------------
// Beside the cards
// ---------------------------------------------------------------------------
void AppsPanel::Place(const RECT& area) {
    m_area = area;
    if (m_hwnd && m_open)
        SetWindowPos(m_hwnd, HWND_TOP, area.left, area.top, area.right - area.left, area.bottom - area.top, SWP_NOACTIVATE);
}

void AppsPanel::Open(bool open) {
    if (!m_hwnd || open == m_open) return;
    m_open = open;
    if (open) {
        ShowWindow(m_hwnd, SW_SHOWNA);
        SetFocus(m_hwnd);  // typing filters at once
        Reload();
    } else {
        ShowWindow(m_hwnd, SW_HIDE);
    }
    if (m_hooks.toggled) m_hooks.toggled(open);  // the window makes room and places the panel (Place)
}

// ---------------------------------------------------------------------------
// The apps
// ---------------------------------------------------------------------------
void AppsPanel::Reload() {
    if (!m_hwnd) return;
    if (m_loading) m_reloadPending = true;  // the running load may have started before the change
    else Load();
}

// What is kept beside the machine at once, what macOS says as soon as it does.
void AppsPanel::Load() {
    m_loading = true;
    m_reloadPending = false;
    if (m_loader.joinable()) m_loader.join();  // its result arrived already: it is ending
    m_loader = std::jthread([hwnd = m_hwnd, generation = ++m_generation, px = m_iconPx, machine = m_hooks.machine(), ask = m_hooks.running(),
                             known = m_loaded](std::stop_token stop) {
        const ComApartment com;
        ComPtr<IWICImagingFactory> wic;
        (void)CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(wic.GetAddressOf()));
        const auto tell = [&](std::vector<Apps::App> apps, bool last, std::wstring failure) {
            auto loaded = std::make_unique<Loaded>();
            loaded->generation = generation;
            loaded->last = last;
            loaded->failure = std::move(failure);
            for (Apps::App& app : apps) {
                if (stop.stop_requested()) return;
                std::vector<std::uint8_t> icon = wic ? Pixels(wic.Get(), app.icon, px) : std::vector<std::uint8_t>();
                const int size = icon.empty() ? 0 : px;
                loaded->apps.push_back({std::move(app), std::move(icon), size, {}});
            }
            Post(hwnd, WM_APPS_LOADED, std::move(loaded));
        };
        auto before = Apps::Known(machine);
        const bool first = before.empty();
        if (!ask || (!known && !first)) tell(std::move(before), !ask, {});
        if (!ask) return;
        if (first)  // the names at once, the icons when they are drawn
            if (auto names = Apps::Ask(machine, false, stop)) tell(std::move(*names), false, {});
        auto apps = Apps::Ask(machine, true, stop);
        if (stop.stop_requested()) return;
        if (apps) tell(std::move(*apps), true, {});
        else tell(Apps::Known(machine), true, apps.error());
    });
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void AppsPanel::OnLoaded(std::unique_ptr<Loaded> loaded) {
    if (loaded->last) m_loading = false;
    if (loaded->generation == m_generation) {
        const App* before = Selected();
        const std::wstring keep = before ? before->app.id : std::wstring();
        for (App& app : loaded->apps)  // what is in progress keeps showing
            for (const App& old : m_apps)
                if (old.app.path == app.app.path) app.busy = old.busy;
        m_apps = std::move(loaded->apps);
        m_loaded = true;
        LayoutParts();
        BuildRows();
        m_selected = -1;
        for (std::size_t i = 0; i < m_rows.size(); ++i)
            if (m_rows[i].section < 0 && (keep.empty() ? m_selected < 0 : m_apps[m_rows[i].app].app.id == keep)) m_selected = static_cast<std::ptrdiff_t>(i);
        if (m_selected < 0) Move(1);
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
    if (loaded->last && loaded->failure.empty()) ListInStart();
    if (loaded->last && m_reloadPending) Load();
}

void AppsPanel::OnAnswers() {
    if (m_open || Apps::Known(m_hooks.machine()).empty()) Reload();
    InstallNext();
}

void AppsPanel::ListInStart() {
    m_lister = std::jthread([before = std::move(m_lister), machine = m_hooks.machine()]() mutable {
        if (before.joinable()) before.join();
        const ComApartment com;
        Apps::ListInStart(Apps::Known(machine));
    });
}

void AppsPanel::OnEnded() {
    for (const fs::path& file : m_waiting) Log(Level::Warning, Text::Format(IDS_ERR_APP_INSTALL, file.filename().wstring(), Text::Get(IDS_NOT_RUNNING)));
    m_waiting.clear();
    if (!m_hwnd) return;
    LayoutParts();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

bool AppsPanel::Matches(const App& app) const {
    return m_filter.empty() || ContainsText(app.app.name, m_filter) || ContainsText(app.app.id, m_filter);
}

void AppsPanel::BuildRows() {
    const auto& f = m_fonts;
    m_rows.clear();
    float y = 0;
    auto section = [&](int kind, auto&& belongs) {
        std::vector<std::size_t> items;
        for (std::size_t i = 0; i < m_apps.size(); ++i)
            if (belongs(m_apps[i]) && Matches(m_apps[i])) items.push_back(i);
        if (items.empty()) return;
        m_rows.push_back({kind, items.size(), y, f.F(kSectionH)});
        y += f.F(kSectionH);
        for (std::size_t i : items) {
            m_rows.push_back({-1, i, y, f.F(kRowH)});
            y += f.F(kRowH);
        }
    };
    section(0, [](const App& a) { return !a.app.apple; });
    section(1, [](const App& a) { return a.app.apple; });
    m_scroll.content = y + f.F(8);
    m_scroll.view = m_list.bottom - m_list.top;
    m_scroll.Clamp();
    if (m_selected >= static_cast<std::ptrdiff_t>(m_rows.size())) m_selected = -1;
    m_access.ChildrenChanged(kAccList);
}

const AppsPanel::App* AppsPanel::Selected() const {
    if (m_selected < 0 || m_selected >= static_cast<std::ptrdiff_t>(m_rows.size())) return nullptr;
    const Row& row = m_rows[static_cast<std::size_t>(m_selected)];
    return row.section < 0 ? &m_apps[row.app] : nullptr;
}

void AppsPanel::Select(std::ptrdiff_t index, bool ensureVisible) {
    if (index < 0 || index >= static_cast<std::ptrdiff_t>(m_rows.size()) || m_rows[static_cast<std::size_t>(index)].section >= 0) return;
    const bool changed = index != m_selected;
    m_selected = index;
    if (ensureVisible) {
        const Row& row = m_rows[static_cast<std::size_t>(index)];
        // The section's header comes along when its first app is selected.
        const bool first = index > 0 && m_rows[static_cast<std::size_t>(index - 1)].section >= 0;
        m_scroll.EnsureVisible(first ? row.top - m_fonts.F(kSectionH) : row.top, row.top + row.height);
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
    if (changed && Access::ClientsListening()) {
        m_access.Selected(AppIds()[m_rows[static_cast<std::size_t>(index)].app]);
        m_access.FocusChanged();
    }
}

// The selection `steps` apps down (negative: up), stopping at the ends.
void AppsPanel::Move(int steps) {
    std::ptrdiff_t at = m_selected;
    const std::ptrdiff_t count = static_cast<std::ptrdiff_t>(m_rows.size());
    const int direction = steps < 0 ? -1 : 1;
    if (at < 0) at = direction > 0 ? -1 : count;
    for (int left = std::abs(steps); left > 0;) {
        std::ptrdiff_t next = at + direction;
        while (next >= 0 && next < count && m_rows[static_cast<std::size_t>(next)].section >= 0) next += direction;
        if (next < 0 || next >= count) break;
        at = next;
        --left;
    }
    if (at >= 0 && at < count) Select(at, true);
}

void AppsPanel::FilterChanged() {
    BuildRows();
    m_scroll.offset = 0;
    m_selected = -1;
    Move(1);
    InvalidateRect(m_hwnd, nullptr, FALSE);
    if (m_selected < 0) {  // nothing matches: the focus is on the search field
        m_access.FocusChanged();
        if (m_loaded && !m_filter.empty()) m_access.Announce(Text::Format(IDS_APPS_NO_MATCH, m_filter), Access::Speech::Polite);
    }
}

void AppsPanel::Paste() {
    if (!OpenClipboard(m_hwnd)) return;
    if (HANDLE data = GetClipboardData(CF_UNICODETEXT)) {
        if (const auto* text = static_cast<const wchar_t*>(GlobalLock(data))) {
            std::wstring line(text);
            GlobalUnlock(data);
            line = line.substr(0, line.find_first_of(L"\r\n"));
            for (wchar_t ch : line)
                if (ch >= 0x20 && m_filter.size() < kMaxFilter) m_filter += ch;
        }
    }
    CloseClipboard();
    FilterChanged();
}

void AppsPanel::Relayout() {
    if (!m_hwnd) return;
    const int px = m_fonts.S(static_cast<int>(kIcon));
    const bool icons = px != m_iconPx;
    m_iconPx = px;
    LayoutParts();
    BuildRows();
    SetWindowTextW(m_hwnd, Text::Get(IDS_APPS_TITLE).c_str());
    if (icons && m_loaded) Reload();  // the icons are scaled for the new DPI
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

// ---------------------------------------------------------------------------
// Actions
// ---------------------------------------------------------------------------
bool AppsPanel::Can(AppAction action) const {
    if (action == AppAction::Refresh) return !m_loading;
    const App* app = Selected();
    if (!app) return false;
    const bool free = app->busy.empty() && !m_managing;
    switch (action) {
    case AppAction::Open: return app->busy.empty();
    case AppAction::Remove: return free && !app->app.apple && m_hooks.running();
    case AppAction::Desktop:
    case AppAction::Finder: return free && m_hooks.running();
    default: return true;
    }
}

void AppsPanel::Run(AppAction action) {
    if (!Can(action)) return;
    if (action == AppAction::Refresh) return Reload();
    const Apps::App app = Selected()->app;  // the list may be read again meanwhile
    switch (action) {
    case AppAction::Open:
        Log(Level::Info, Text::Format(IDS_LOG_APP_OPEN, app.name));
        if (m_hooks.running()) Manage(action, app);
        else (void)m_hooks.start(app.id);
        break;
    case AppAction::Shortcut: {
        const auto made = Apps::MakeShortcut(app);
        Log(made ? Level::Success : Level::Error, made ? Text::Format(IDS_LOG_APP_SHORTCUT, app.name) : made.error());
        break;
    }
    case AppAction::CopyName:
        if (CopyToClipboard(m_hwnd, app.id)) Log(Level::Info, Text::Format(IDS_LOG_APP_COPIED, app.id));
        break;
    case AppAction::Remove:
        if (!Confirm(
                GetAncestor(m_hwnd, GA_ROOT), Text::Format(IDS_APPS_REMOVE_HEADING, app.name), Text::Get(IDS_APPS_REMOVE_TEXT), Text::Get(IDS_APPS_REMOVE_OK),
                true))
            break;
        [[fallthrough]];
    default: Manage(action, app); break;
    }
}

// What macOS does itself, on a worker.
void AppsPanel::OpenApp(const std::wstring& id) {
    Log(Level::Info, Text::Format(IDS_LOG_APP_OPEN, id));
    Manage(AppAction::Open, {.id = id});
}

void AppsPanel::Manage(AppAction action, const Apps::App& app) {
    if (m_managing) {  // several shortcuts, one after the other, while macOS starts: none of them is lost
        if (action == AppAction::Open && !std::ranges::contains(m_opensNext, app.id)) m_opensNext.push_back(app.id);
        return;
    }
    if (action == AppAction::Remove)
        for (App& a : m_apps)
            if (a.app.path == app.path) a.busy = Text::Get(IDS_APPS_REMOVING);
    m_managing = true;
    InvalidateRect(m_hwnd, nullptr, FALSE);
    if (m_manager.joinable()) m_manager.join();  // the previous one reported already
    m_manager = std::jthread([hwnd = m_hwnd, action, app] {
        auto result = action == AppAction::Open      ? Apps::OpenApart(app.id)
                      : action == AppAction::Desktop ? Apps::Open(app.id)
                      : action == AppAction::Finder  ? Apps::ShowInFinder(app)
                                                     : Apps::MoveToTrash(app);
        Post(hwnd, WM_APPS_MANAGED, std::make_unique<Managed>(action, app, std::move(result)));
    });
}

void AppsPanel::OnManaged(const Managed& done) {
    m_managing = false;
    for (App& a : m_apps)
        if (a.app.path == done.app.path) a.busy.clear();
    if (!done.result) Log(Level::Error, done.result.error());
    else if (done.action == AppAction::Remove) {
        Log(Level::Success, Text::Format(IDS_LOG_APP_REMOVED, done.app.name));
        Reload();
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
    if (m_opensNext.empty()) return;
    const Apps::App next{.id = std::move(m_opensNext.front())};
    m_opensNext.pop_front();
    Manage(AppAction::Open, next);
}

// ---------------------------------------------------------------------------
// Installing files of Windows
// ---------------------------------------------------------------------------
void AppsPanel::Install(std::vector<fs::path> files) {
    std::error_code ignored;
    for (fs::path& file : files) {
        if (fs::is_regular_file(file, ignored)) m_waiting.push_back(std::move(file));
        else Log(Level::Error, Text::Format(IDS_ERR_APP_FOLDER, file.filename().wstring()));
    }
    if (m_waiting.empty()) return;
    if (m_hooks.running()) return InstallNext();
    if (!m_hooks.start({})) m_waiting.clear();  // OnAnswers goes on when macOS listens
    LayoutParts();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void AppsPanel::InstallNext() {
    if (!m_installing.empty() || m_waiting.empty()) return;
    const fs::path file = std::move(m_waiting.front());
    m_waiting.pop_front();
    m_installing = file.filename().wstring();
    m_step = Apps::Step::Sending;
    m_part = 0;
    if (m_installer.joinable()) m_installer.join();
    m_installer = std::jthread([hwnd = m_hwnd, file](std::stop_token stop) {
        int told = -1;
        const Apps::InstallHooks hooks{
            .progress = [&](Apps::Step step, double part) {
                const int now = static_cast<int>(step) * 1000 + static_cast<int>(part * 100);
                if (std::exchange(told, now) != now) Post(hwnd, WM_APPS_PROGRESS, std::make_unique<Progress>(step, part));
            },
            .trust = [&](const std::wstring& signer) {
                const Trust question{file.filename().wstring(), signer};
                return SendMessageW(hwnd, WM_APPS_TRUST, 0, reinterpret_cast<LPARAM>(&question)) != 0;
            }};
        auto result = Apps::Install(file, hooks, stop);
        Post(hwnd, WM_APPS_FINISHED, std::make_unique<Finished>(file.filename().wstring(), std::move(result)));
    });
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

bool AppsPanel::Trusted(const Trust& question) const {
    return Confirm(
        GetAncestor(m_hwnd, GA_ROOT), Text::Format(IDS_APPS_TRUST_HEADING, question.file),
        question.signer.empty() ? Text::Get(IDS_APPS_TRUST_UNSIGNED) : Text::Format(IDS_APPS_TRUST_SIGNED, question.signer), Text::Get(IDS_APPS_TRUST_OK),
        true);
}

void AppsPanel::OnFinished(const Finished& done) {
    m_installing.clear();
    if (!done.result) Log(Level::Error, done.result.error());
    else if (done.result->opened) Log(Level::Info, Text::Format(IDS_LOG_APP_CONTINUES, done.file));
    else {
        for (const std::wstring& name : done.result->names) Log(Level::Success, Text::Format(IDS_LOG_APP_INSTALLED, name));
        if (done.result->names.empty()) Log(Level::Success, Text::Format(IDS_LOG_APP_INSTALLED, done.file));
        if (m_open) Reload();
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
    InstallNext();
}

void AppsPanel::Dropped(HDROP drop) {
    std::vector<fs::path> files(DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0));
    for (UINT i = 0; i < files.size(); ++i) {
        std::wstring name(DragQueryFileW(drop, i, nullptr, 0), L'\0');
        DragQueryFileW(drop, i, name.data(), static_cast<UINT>(name.size()) + 1);
        files[i] = std::move(name);
    }
    DragFinish(drop);
    Install(std::move(files));
}

// ---------------------------------------------------------------------------
// Layout and painting
// ---------------------------------------------------------------------------
std::wstring AppsPanel::NoteText() const { return m_loaded && !m_hooks.running() ? Text::Get(IDS_APPS_OFFLINE) : std::wstring(); }

std::wstring AppsPanel::EmptyText() const {
    if (!m_loaded || (m_apps.empty() && m_loading)) return Text::Get(IDS_APPS_LOADING);
    return m_filter.empty() ? Text::Get(IDS_APPS_NONE) : Text::Format(IDS_APPS_NO_MATCH, m_filter);
}

std::wstring AppsPanel::DropText() const {
    if (m_installing.empty()) return m_waiting.empty() ? Text::Get(IDS_APPS_DROP) : Text::Format(IDS_APPS_WAITING, m_waiting.front().filename().wstring());
    return Text::Format(
        m_step == Apps::Step::Sending    ? IDS_APPS_SENDING
        : m_step == Apps::Step::Checking ? IDS_APPS_CHECKING
                                         : IDS_APPS_INSTALLING,
        m_installing);
}

void AppsPanel::LayoutParts() {
    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    const auto& f = m_fonts;
    const float W = static_cast<float>(rc.right), H = static_cast<float>(rc.bottom), p = f.F(kPad);
    m_header = {0, 0, W, f.F(kHeaderH)};
    const float b = f.F(32), by = (m_header.bottom - b) / 2 + f.F(2);
    m_close = {W - p + f.F(6) - b, by, W - p + f.F(6), by + b};
    m_refresh = {m_close.left - f.F(2) - b, by, m_close.left - f.F(2), by + b};
    m_search = {p, m_header.bottom, W - p, m_header.bottom + f.F(kSearchH)};
    float y = m_search.bottom;
    if (const std::wstring note = NoteText(); !note.empty()) {
        const float h = TextHeight(f, Font::Caption, note, W - 2 * p);
        m_note = {p, y + f.F(10), W - p, y + f.F(10) + h};
        y = m_note.bottom;
    } else {
        m_note = {p, y, W - p, y};
    }
    m_drop = {p, H - p - f.F(kDropH), W - p, H - p};
    m_list = {0, y + f.F(10), W, std::max(y + f.F(10), m_drop.top - f.F(10))};
    m_scroll.view = m_list.bottom - m_list.top;
    m_scroll.Clamp();
}

RECT AppsPanel::ListRect() const {
    return {static_cast<LONG>(m_list.left), static_cast<LONG>(m_list.top), static_cast<LONG>(m_list.right), static_cast<LONG>(m_list.bottom)};
}

float AppsPanel::RowTop(std::size_t index) const { return m_list.top + m_rows[index].top - m_scroll.offset; }

D2D1_RECT_F AppsPanel::ActionRect(float rowTop, float rowHeight, int slot) const {
    const auto& f = m_fonts;
    const float s = f.F(kAction), right = m_list.right - f.F(18) - static_cast<float>(slot) * (s + f.F(2)), mid = rowTop + rowHeight / 2;
    return {right - s, mid - s / 2, right, mid + s / 2};
}

AppsPanel::HitResult AppsPanel::HitTest(POINT p) const {
    const float x = static_cast<float>(p.x), y = static_cast<float>(p.y);
    auto in = [&](const D2D1_RECT_F& r) { return x >= r.left && x < r.right && y >= r.top && y < r.bottom; };
    if (in(m_refresh)) return {Hit::Refresh};
    if (in(m_close)) return {Hit::Close};
    if (in(m_search)) return {Hit::Search};
    if (in(m_drop)) return {Hit::Drop};
    if (!in(m_list)) return {};
    for (std::size_t i = 0; i < m_rows.size(); ++i) {
        const Row& row = m_rows[i];
        const float top = RowTop(i);
        if (y < top || y >= top + row.height) continue;
        if (row.section >= 0) return {};
        const App& app = m_apps[row.app];
        if (app.busy.empty()) {
            if (in(ActionRect(top, row.height, 0))) return {Hit::More, i};
            if (!app.app.apple && in(ActionRect(top, row.height, 1))) return {Hit::Remove, i};
            if (in(ActionRect(top, row.height, 2))) return {Hit::Open, i};
        }
        return {Hit::Row, i};
    }
    return {};
}

void AppsPanel::PaintRow(Canvas& c, std::size_t index) {
    const auto& f = m_fonts;
    const Row& row = m_rows[index];
    const float y = RowTop(index), W = m_list.right;
    if (row.section >= 0) {
        const D2D1_COLOR_F color = row.section == 0 ? Color::AccentText : Color::Text2;
        const std::wstring name = Text::Get(NameOf(row.section));
        const D2D1_RECT_F r{f.F(kPad), y + f.F(12), W - f.F(kPad), y + row.height};
        c.Text(name, r, Font::Label, color);
        c.Text(std::format(L"{}", row.app), {r.left + c.Width(name, Font::Label) + f.F(8), r.top, r.right, r.bottom}, Font::Caption, Color::Text3);
        return;
    }
    const App& app = m_apps[row.app];
    const bool selected = static_cast<std::ptrdiff_t>(index) == m_selected;
    const bool hot = m_hot.what != Hit::None && m_hot.row == index && m_hot.what != Hit::Refresh && m_hot.what != Hit::Close &&
                     m_hot.what != Hit::Search && m_hot.what != Hit::Drop;
    const D2D1_RECT_F box{f.F(6), y + f.F(2), W - f.F(12), y + row.height - f.F(2)};
    DrawListSelection(c, box, selected, m_focused, hot, app.app.apple ? Color::Text2 : Color::AccentText);
    const float mid = y + row.height / 2;

    const float iconLeft = std::round(f.F(18)), iconTop = std::round(mid - static_cast<float>(m_iconPx) / 2);
    const D2D1_RECT_F iconRect{iconLeft, iconTop, iconLeft + static_cast<float>(m_iconPx), iconTop + static_cast<float>(m_iconPx)};
    ComPtr<ID2D1Bitmap> bitmap;
    if (app.iconPx > 0 &&
        SUCCEEDED(c.target().CreateBitmap(D2D1::SizeU(static_cast<UINT32>(app.iconPx), static_cast<UINT32>(app.iconPx)), app.icon.data(),
                                          static_cast<UINT32>(app.iconPx) * 4,
                                          D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)),
                                          bitmap.GetAddressOf()))) {
        c.target().DrawBitmap(bitmap.Get(), iconRect, app.busy.empty() ? 1.0f : 0.45f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    } else {
        c.Fill(iconRect, Color::Control, f.F(6));
        c.Text(std::wstring(1, Icon::AllApps), iconRect, Font::Icon, Color::Text3, Align::Center);
    }

    const bool actions = (hot || selected) && app.busy.empty();
    const float textLeft = f.F(62), textRight = actions ? ActionRect(y, row.height, 2).left - f.F(4) : box.right - f.F(8);
    c.Text(app.app.name, {textLeft, y + f.F(7), textRight, y + f.F(27)}, Font::Body, app.busy.empty() ? Color::Text : Color::TextDisabled);
    c.Text(app.busy.empty() ? app.app.id : app.busy, {textLeft, y + f.F(27), textRight, y + f.F(45)}, Font::Caption,
           app.busy.empty() ? Color::Text3 : Color::AccentText);
    if (!actions) return;
    struct Slot {
        int slot;
        Hit hit;
        wchar_t glyph;
        bool shown;
    };
    const Slot slots[] = {{2, Hit::Open, Icon::Play, true},
                          {1, Hit::Remove, Icon::Delete, !app.app.apple},
                          {0, Hit::More, Icon::More, true}};
    for (const Slot& s : slots) {
        if (!s.shown) continue;
        const D2D1_RECT_F r = ActionRect(y, row.height, s.slot);
        const bool under = m_hot.what == s.hit && m_hot.row == index;
        if (under) c.Fill(r, Color::ControlHot, f.F(4));
        const D2D1_COLOR_F color = !under                    ? Color::Text2
                                   : s.hit == Hit::Remove ? Color::Critical
                                   : s.hit == Hit::Open    ? Color::AccentText
                                                             : Color::Text;
        c.Text(std::wstring(1, s.glyph), r, Font::Icon, color, Align::Center);
    }
}

void AppsPanel::Paint() {
    PaintScope ps(m_hwnd);
    RECT client{};
    GetClientRect(m_hwnd, &client);
    m_tips.Cut().clear();
    Ui::Paint(ps.dc(), client, m_fonts, [&](Canvas& c) {
        c.CollectCut(&m_tips.Cut());
        const auto& f = m_fonts;
        const float W = static_cast<float>(client.right), H = static_cast<float>(client.bottom), p = f.F(kPad);
        // A card like the main window's: its colour over the window's background (Mica shows through).
        c.Clear(Graphics::Get().Base());
        c.Fill({0, 0, W, H}, Color::Card, f.F(kCorner));
        c.Stroke({0, 0, W, H}, Color::CardStroke, f.F(kCorner));

        // Header: title and count, refresh and close.
        const std::wstring title = Text::Get(IDS_APPS_TITLE);
        const D2D1_RECT_F titleRect{p, m_header.top + f.F(4), m_refresh.left - f.F(8), m_header.bottom};
        c.Text(title, titleRect, Font::Title, Color::Text);
        if (m_loaded)
            c.Text(
                m_apps.empty() ? std::wstring() : std::format(L"{}", m_apps.size()),
                {titleRect.left + c.Width(title, Font::Title) + f.F(10), titleRect.top + f.F(3), titleRect.right, titleRect.bottom}, Font::Caption,
                Color::Text3);
        for (const auto& [rect, hit, glyph] : {std::tuple{m_refresh, Hit::Refresh, Icon::Refresh}, std::tuple{m_close, Hit::Close, Icon::Close}}) {
            if (m_hot.what == hit) c.Fill(rect, Color::ControlHot, f.F(4));
            const D2D1_COLOR_F color = hit == Hit::Refresh && m_loading ? Color::AccentText : Color::Text2;  // blue while reading
            c.Text(std::wstring(1, glyph), rect, Font::Icon, color, Align::Center);
        }

        // Search field: typing anywhere in the panel filters.
        c.Fill(m_search, m_hot.what == Hit::Search ? Color::ControlHot : Color::Control, f.F(4));
        c.Stroke(m_search, Color::ControlStroke, f.F(4));
        c.Fill({m_search.left + f.F(1), m_search.bottom - f.F(m_focused ? 2.0f : 1.0f), m_search.right - f.F(1), m_search.bottom},
               m_focused ? Color::Accent : Color::InputStroke);
        c.Text(std::wstring(1, Icon::Search), {m_search.left + f.F(10), m_search.top, m_search.left + f.F(28), m_search.bottom}, Font::IconSmall,
               Color::Text3);
        const D2D1_RECT_F textRect{m_search.left + f.F(34), m_search.top, m_search.right - f.F(10), m_search.bottom};
        if (m_filter.empty()) c.Text(Text::Get(IDS_APPS_SEARCH), textRect, Font::Body, Color::Text3);
        else c.Text(m_filter, textRect, Font::Body, Color::Text);
        if (m_focused) {
            const float x = std::min(textRect.left + (m_filter.empty() ? 0 : c.Width(m_filter, Font::Body)) + f.F(1), textRect.right);
            const float midY = (m_search.top + m_search.bottom) / 2;
            c.Line({x, midY - f.F(8)}, {x, midY + f.F(8)}, Color::Text, f.F(1));
        }
        if (m_note.bottom > m_note.top) c.Paragraph(NoteText(), m_note, Font::Caption, Color::Text3);

        // The list
        c.PushClip(m_list);
        if (m_rows.empty()) {
            const std::wstring empty = EmptyText();
            c.Text(empty, {m_list.left + p, m_list.top, m_list.right - p, m_list.top + f.F(60)}, Font::Caption, Color::Text3, Align::Center);
        }
        for (std::size_t i = 0; i < m_rows.size(); ++i) {
            const float top = RowTop(i);
            if (top + m_rows[i].height >= m_list.top && top <= m_list.bottom) PaintRow(c, i);
        }
        c.PopClip();
        m_scroll.Draw(c, ListRect());

        PaintDrop(c);
    });
}

// Files dropped anywhere on the panel install; a click opens the file dialog.
void AppsPanel::PaintDrop(Canvas& c) {
    const auto& f = m_fonts;
    const bool hot = m_hot.what == Hit::Drop, busy = !m_installing.empty() && m_part >= 0;  // busy: with a bar
    if (hot) c.Fill(m_drop, Color::Hover, f.F(6));
    ComPtr<ID2D1StrokeStyle> dashes;
    ComPtr<ID2D1SolidColorBrush> brush;
    const D2D1_STROKE_STYLE_PROPERTIES style = D2D1::StrokeStyleProperties(
        D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT, D2D1_LINE_JOIN_MITER, 10.0f, D2D1_DASH_STYLE_DASH);
    if (SUCCEEDED(Graphics::Get().D2D()->CreateStrokeStyle(style, nullptr, 0, dashes.GetAddressOf())) &&
        SUCCEEDED(c.target().CreateSolidColorBrush(hot ? Color::AccentText : Color::Text3, brush.GetAddressOf())))
        c.target().DrawRoundedRectangle(D2D1::RoundedRect(Inset(m_drop, 0.5f, 0.5f), f.F(6), f.F(6)), brush.Get(), f.F(1), dashes.Get());
    c.Text(
        std::wstring(1, Icon::Upload), {m_drop.left + f.F(12), m_drop.top, m_drop.left + f.F(42), m_drop.bottom}, Font::Icon, Color::AccentText, Align::Center);
    const std::wstring text = DropText();
    const float left = m_drop.left + f.F(50), width = m_drop.right - f.F(12) - left, bar = busy ? f.F(12) : 0;
    const float h = std::min(c.ParagraphHeight(text, width, Font::Caption), f.F(kDropH - 16) - bar), top = (m_drop.top + m_drop.bottom - h - bar) / 2;
    c.Paragraph(text, {left, top, left + width, top + h + f.F(2)}, Font::Caption, hot ? Color::Text : Color::Text2);
    if (!busy) return;
    const D2D1_RECT_F track{left, top + h + f.F(7), left + width, top + h + f.F(11)};
    c.Fill(track, Color::Track, f.F(2));
    if (m_part > 0) c.Fill({track.left, track.top, track.left + width * static_cast<float>(std::min(m_part, 1.0)), track.bottom}, Color::AccentText, f.F(2));
}

// ---------------------------------------------------------------------------
// Input
// ---------------------------------------------------------------------------
LRESULT AppsPanel::Handle(UINT message, WPARAM wParam, LPARAM lParam) {
    m_tips.Handle(m_hwnd, message, wParam, lParam);  // only watches
    if (LRESULT result = 0; m_access.Handle(message, wParam, lParam, result)) return result;
    switch (message) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        Paint();
        return 0;
    case WM_SIZE:
        LayoutParts();
        BuildRows();
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return 0;
    case WM_SETFOCUS:
    case WM_KILLFOCUS:
        m_focused = message == WM_SETFOCUS;
        InvalidateRect(m_hwnd, nullptr, FALSE);  // UI Automation asks which element has the focus itself
        return 0;
    case WM_GETDLGCODE: {
        // Arrows and typing for the list; Enter, Esc, Delete and Backspace too (the dialog manager of
        // the main window would turn Enter and Esc into its own commands).
        LRESULT code = DLGC_WANTARROWS | DLGC_WANTCHARS;
        if (const auto* msg = reinterpret_cast<const MSG*>(lParam); msg && msg->message == WM_KEYDOWN &&
            (msg->wParam == VK_RETURN || msg->wParam == VK_ESCAPE || msg->wParam == VK_DELETE || msg->wParam == VK_BACK))
            code |= DLGC_WANTMESSAGE;
        return code;
    }
    case WM_KEYDOWN: {
        const int page = std::max(1, static_cast<int>(m_scroll.view / m_fonts.F(kRowH)) - 1);
        switch (wParam) {
        case VK_UP: Move(-1); break;
        case VK_DOWN: Move(1); break;
        case VK_PRIOR: Move(-page); break;
        case VK_NEXT: Move(page); break;
        case VK_HOME: Move(-static_cast<int>(m_rows.size())); break;
        case VK_END: Move(static_cast<int>(m_rows.size())); break;
        case VK_RETURN: Run(AppAction::Open); break;
        case VK_DELETE: Run(AppAction::Remove); break;
        case VK_ESCAPE:
            if (!m_filter.empty()) {
                m_filter.clear();
                FilterChanged();
            } else {
                Open(false);
            }
            break;
        case VK_BACK:
            if (!m_filter.empty()) {
                m_filter.pop_back();
                FilterChanged();
            }
            break;
        case 'V':
            if (GetKeyState(VK_CONTROL) & 0x8000) Paste();
            break;
        default: return DefWindowProcW(m_hwnd, message, wParam, lParam);
        }
        return 0;
    }
    case WM_CHAR:
        if (wParam >= 0x20 && wParam != 0x7F && m_filter.size() < kMaxFilter) {
            m_filter += static_cast<wchar_t>(wParam);
            FilterChanged();
        }
        return 0;
    case WM_MOUSEMOVE: {
        if (!m_tracking) {
            TRACKMOUSEEVENT tme{sizeof tme, TME_LEAVE, m_hwnd, 0};
            m_tracking = TrackMouseEvent(&tme) != FALSE;
        }
        const POINT p{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        const RECT list = ListRect();
        bool dirty = (m_scroll.dragging || (p.y >= list.top && p.y < list.bottom)) && m_scroll.MouseMove(p, list, m_fonts);
        if (!m_scroll.dragging && m_scroll.hot && (p.y < list.top || p.y >= list.bottom)) {
            m_scroll.hot = false;
            dirty = true;
        }
        const HitResult hit = m_scroll.dragging || m_scroll.hot ? HitResult{} : HitTest(p);
        if (hit.what != m_hot.what || hit.row != m_hot.row) {
            m_hot = hit;
            dirty = true;
        }
        if (dirty) InvalidateRect(m_hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_MOUSELEAVE:
        m_tracking = false;
        if (m_hot.what != Hit::None || m_scroll.hot) {
            m_hot = {};
            m_scroll.hot = false;
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK: {
        SetFocus(m_hwnd);
        const POINT p{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        const RECT list = ListRect();
        if (p.y >= list.top && p.y < list.bottom && m_scroll.MouseDown(p, list, m_fonts)) {
            SetCapture(m_hwnd);
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        }
        const HitResult hit = HitTest(p);
        switch (hit.what) {
        case Hit::Refresh: Run(AppAction::Refresh); break;
        case Hit::Close: Open(false); break;
        case Hit::Drop:
            if (m_hooks.pick) m_hooks.pick();
            break;
        case Hit::Row:
            Select(static_cast<std::ptrdiff_t>(hit.row), true);
            if (message == WM_LBUTTONDBLCLK) Run(AppAction::Open);
            break;
        case Hit::Open:
            Select(static_cast<std::ptrdiff_t>(hit.row), false);
            Run(AppAction::Open);
            break;
        case Hit::Remove:
            Select(static_cast<std::ptrdiff_t>(hit.row), false);
            Run(AppAction::Remove);
            break;
        case Hit::More: {
            Select(static_cast<std::ptrdiff_t>(hit.row), false);
            const D2D1_RECT_F r = ActionRect(RowTop(hit.row), m_rows[hit.row].height, 0);
            POINT s{static_cast<LONG>(r.left), static_cast<LONG>(r.bottom)};
            ClientToScreen(m_hwnd, &s);
            if (m_hooks.menu) m_hooks.menu(s);
            break;
        }
        default: break;
        }
        return 0;
    }
    case WM_LBUTTONUP:
        if (m_scroll.dragging) {
            m_scroll.dragging = false;
            ReleaseCapture();
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_CAPTURECHANGED:
        m_scroll.dragging = false;
        return 0;
    case WM_MOUSEWHEEL:
        if (m_scroll.Wheel(GET_WHEEL_DELTA_WPARAM(wParam), WheelStep(m_fonts, m_fonts.F(kRowH)))) {
            POINT p{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ScreenToClient(m_hwnd, &p);
            m_hot = HitTest(p);
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_CONTEXTMENU: {
        POINT s{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        if (s.x == -1 && s.y == -1) {  // keyboard: at the selected app's "More" button
            if (Selected()) ShowMenu(static_cast<std::size_t>(m_selected));
            return 0;
        } else {
            POINT p = s;
            ScreenToClient(m_hwnd, &p);
            const HitResult hit = HitTest(p);
            if (hit.what != Hit::Row && hit.what != Hit::Open && hit.what != Hit::Remove && hit.what != Hit::More) return 0;
            Select(static_cast<std::ptrdiff_t>(hit.row), false);
        }
        if (m_hooks.menu) m_hooks.menu(s);
        return 0;
    }
    case WM_DROPFILES:
        Dropped(reinterpret_cast<HDROP>(wParam));
        return 0;
    case WM_APPS_LOADED:
        OnLoaded(Take<Loaded>(lParam));
        return 0;
    case WM_APPS_MANAGED:
        OnManaged(*Take<Managed>(lParam));
        return 0;
    case WM_APPS_PROGRESS: {
        const auto now = Take<Progress>(lParam);
        m_step = now->step;
        m_part = now->part;
        const RECT r{static_cast<LONG>(m_drop.left), static_cast<LONG>(m_drop.top), static_cast<LONG>(m_drop.right), static_cast<LONG>(m_drop.bottom)};
        InvalidateRect(m_hwnd, &r, FALSE);
        return 0;
    }
    case WM_APPS_FINISHED:
        OnFinished(*Take<Finished>(lParam));
        return 0;
    case WM_APPS_TRUST: return Trusted(*reinterpret_cast<const Trust*>(lParam));
    case WM_DESTROY:
        m_access.Detach();
        return 0;
    }
    return DefWindowProcW(m_hwnd, message, wParam, lParam);
}

// ---------------------------------------------------------------------------
// Screen readers
// ---------------------------------------------------------------------------
std::vector<int> AppsPanel::AppIds() const {
    std::vector<int> ids;
    ids.reserve(m_apps.size());
    std::unordered_set<int> taken;
    for (const App& app : m_apps) {
        int id = kAccApp + 4 * static_cast<int>(std::hash<std::wstring>{}(app.app.path) % 0x1FFFFF);
        while (!taken.insert(id).second) id += 4;  // two apps in one slot: the later one (by name) moves on
        ids.push_back(id);
    }
    return ids;
}

std::ptrdiff_t AppsPanel::RowOfApp(std::size_t app) const {
    for (std::size_t i = 0; i < m_rows.size(); ++i)
        if (m_rows[i].section < 0 && m_rows[i].app == app) return static_cast<std::ptrdiff_t>(i);
    return -1;
}

void AppsPanel::ShowMenu(std::size_t row) {
    Select(static_cast<std::ptrdiff_t>(row), true);
    const D2D1_RECT_F r = ActionRect(RowTop(row), m_rows[row].height, 0);
    POINT s{static_cast<LONG>(r.left), static_cast<LONG>(r.bottom)};
    ClientToScreen(m_hwnd, &s);
    if (m_hooks.menu) m_hooks.menu(s);
}

void AppsPanel::AccessElements(std::vector<Access::Element>& out) {
    const auto& f = m_fonts;
    auto add = [&](int id, int parent, Access::Role role, std::wstring name, const D2D1_RECT_F& r) -> Access::Element& {
        Access::Element e;
        e.id = id;
        e.parent = parent;
        e.role = role;
        e.name = std::move(name);
        e.bounds = {std::lround(r.left), std::lround(r.top), std::lround(r.right), std::lround(r.bottom)};
        out.push_back(std::move(e));
        return out.back();
    };
    std::wstring title = Text::Get(IDS_APPS_TITLE);
    if (!m_apps.empty()) title += std::format(L" ({})", m_apps.size());
    add(kAccHeading, 0, Access::Role::Heading, title, {f.F(kPad), m_header.top, m_refresh.left, m_header.bottom}).level = 1;
    {
        auto& refresh = add(kAccRefresh, 0, Access::Role::Button, Text::Get(IDS_MI_APPS_REFRESH), m_refresh);
        refresh.invoke = true;
        refresh.enabled = !m_loading;
    }
    add(kAccClose, 0, Access::Role::Button, Text::Get(IDS_CLOSE), m_close).invoke = true;
    {
        auto& search = add(kAccSearch, 0, Access::Role::Edit, Text::Get(IDS_APPS_SEARCH), m_search);
        search.value = m_filter;
        search.editable = search.focusable = true;
    }
    if (const std::wstring note = NoteText(); !note.empty()) add(kAccNote, 0, Access::Role::Text, note, m_note);
    add(kAccList, 0, Access::Role::List, Text::Get(IDS_APPS_TITLE), m_list).selectable = true;
    if (m_rows.empty()) {
        const std::wstring empty = EmptyText();
        add(kAccEmpty, kAccList, Access::Role::Text, empty, {m_list.left, m_list.top, m_list.right, m_list.top + f.F(60)});
    }
    const std::vector<int> ids = AppIds();
    int group = kAccList, position = 0, count = 0;
    for (std::size_t i = 0; i < m_rows.size(); ++i) {
        const Row& row = m_rows[i];
        const float top = RowTop(i);
        const bool hidden = top + row.height <= m_list.top || top >= m_list.bottom;
        if (row.section >= 0) {  // a section: a group with its apps
            group = kAccSection + row.section;
            position = 0;
            count = static_cast<int>(row.app);
            add(group, kAccList, Access::Role::Group, std::format(L"{} ({})", Text::Get(NameOf(row.section)), row.app),
                {m_list.left, top, m_list.right, top + row.height + static_cast<float>(count) * f.F(kRowH)});
            continue;
        }
        const App& app = m_apps[row.app];
        const int id = ids[row.app];
        {
            auto& item = add(id, group, Access::Role::ListItem, app.app.name, {f.F(6), top, m_list.right - f.F(12), top + row.height});
            item.help = app.app.id;
            item.status = app.busy;
            item.position = ++position;
            item.count = count;
            item.selectable = item.focusable = true;
            item.selected = static_cast<std::ptrdiff_t>(i) == m_selected;
            item.invoke = app.busy.empty();
            item.offscreen = hidden;
        }
        if (!app.busy.empty()) continue;
        // Its buttons (drawn under the mouse and on the selected app; Enter, Delete and the menu key do the same).
        auto button = [&](int part, int slot, UINT text) {
            auto& b = add(id + part, id, Access::Role::Button, Text::Get(text), ActionRect(top, row.height, slot));
            b.invoke = true;
            b.offscreen = hidden;
        };
        button(1, 2, IDS_MI_APP_OPEN);
        if (!app.app.apple) button(2, 1, IDS_MI_APP_REMOVE);
        button(3, 0, IDS_ACC_MORE);
    }
    add(kAccDrop, 0, Access::Role::Button, DropText(), m_drop).invoke = true;
}

int AppsPanel::AccessFocus() {
    if (!Selected()) return kAccSearch;  // typing filters the list
    return AppIds()[m_rows[static_cast<std::size_t>(m_selected)].app];
}

void AppsPanel::AccessAction(int id, Access::Action action, const std::wstring& value) {
    using Access::Action;
    switch (id) {
    case kAccRefresh:
        if (action == Action::Invoke) Run(AppAction::Refresh);
        return;
    case kAccClose:
        if (action == Action::Invoke) Open(false);
        return;
    case kAccDrop:
        if (action == Action::Invoke && m_hooks.pick) m_hooks.pick();
        return;
    case kAccSearch:
        if (action == Action::SetValue) {
            m_filter.clear();
            for (wchar_t ch : value)
                if (ch >= 0x20 && ch != 0x7F && m_filter.size() < kMaxFilter) m_filter += ch;
            FilterChanged();
        } else if (action == Action::Focus) {
            SetFocus(m_hwnd);
        }
        return;
    default: break;
    }
    if (id < kAccApp) return;
    const int part = (id - kAccApp) % 4, base = id - part;
    const std::vector<int> ids = AppIds();
    const auto it = std::ranges::find(ids, base);
    if (it == ids.end()) return;
    const std::ptrdiff_t row = RowOfApp(static_cast<std::size_t>(it - ids.begin()));
    if (row < 0) return;
    if (action == Action::ScrollIntoView) {
        const Row& r = m_rows[static_cast<std::size_t>(row)];
        m_scroll.EnsureVisible(r.top, r.top + r.height);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    if (part == 3 && action == Action::Invoke) {
        ShowMenu(static_cast<std::size_t>(row));
        return;
    }
    Select(row, true);
    if (action == Action::Focus) SetFocus(m_hwnd);  // after: the focus lands on the app
    if (action != Action::Invoke) return;
    if (part == 2) Run(AppAction::Remove);
    else Run(AppAction::Open);
}

}  // namespace WM::Ui
