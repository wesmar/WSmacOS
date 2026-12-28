// WSmacOS © 2026 Marek Wesołowski - wesmar
// Main window: creation, message loop and window procedure.
#include "gui/MainWindow.h"
#include "gui/MainWindowDetail.h"
#include "support/Config.h"
#include "support/Settings.h"
#include <windowsx.h>
#include <CommCtrl.h>
#include <Dbt.h>
#include <algorithm>
#include <cmath>

namespace WM::Ui {
using namespace MainWindowDetail;

Result<bool> MainWindow::Create(int showCommand, const std::optional<std::wstring>& open) {
    // One window per session: a second start brings the open one forward (also when it was hidden or
    // minimized) and ends quietly. Starts at the same moment take turns, so the later one finds the
    // first one's window; Windows ends the turn of a process that died in between.
    struct Turn {
        KernelHandle mutex{CreateMutexW(nullptr, FALSE, L"Local\\WSmacOS.MainWindow")};
        bool held = false;
        Turn() {
            const DWORD wait = mutex ? WaitForSingleObject(mutex.get(), INFINITE) : WAIT_FAILED;
            held = wait == WAIT_OBJECT_0 || wait == WAIT_ABANDONED;
        }
        ~Turn() {
            if (held) ReleaseMutex(mutex.get());
        }
        Turn(const Turn&) = delete;
        Turn& operator=(const Turn&) = delete;
    } const turn;
    if (HWND existing = FindWindowW(kClassName, nullptr)) {
        if (open && open->empty()) return false;  // macOS alone, in the background: the person has our window already
        if (IsIconic(existing)) ShowWindow(existing, SW_RESTORE);
        else if (!IsWindowVisible(existing)) ShowWindow(existing, SW_SHOW);
        SetForegroundWindow(existing);
        return false;
    }
    WNDCLASSEXW wc{sizeof wc};
    wc.lpfnWndProc = Proc;
    wc.hInstance = m_instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));  // transparent on Mica
    wc.lpszClassName = kClassName;
    // Each size drawn from the best image in icon.ico, not a scaled 32 px one.
    LoadIconWithScaleDown(m_instance, MAKEINTRESOURCEW(IDI_APP), GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), m_icon.put());
    LoadIconWithScaleDown(m_instance, MAKEINTRESOURCEW(IDI_APP), GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON),
                          m_smallIcon.put());
    wc.hIcon = m_icon ? m_icon.get() : LoadIconW(nullptr, IDI_APPLICATION);
    wc.hIconSm = m_smallIcon.get();
    if (!RegisterClassExW(&wc)) return Fail(ErrorText(L"RegisterClassExW", GetLastError()));
    if (!Graphics::Get().Ready()) return Fail(Graphics::Get().Failure());

    m_hwnd = CreateWindowExW(0, kClassName, Config::kAppTitle, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT, 640,
                             720, nullptr, nullptr, m_instance, this);
    if (!m_hwnd) return Fail(ErrorText(L"CreateWindowExW", GetLastError()));
    if (open) m_openFirst.push_back(*open);
    RestorePlacement(open ? SW_HIDE : showCommand);
    Log(Level::Info, Text::Format(IDS_LOG_STARTED, Config::kAppTitle, Config::kAppVersion));
    Refresh();  // the computer is examined after the window is visible
    return true;
}

bool MainWindow::TellOpenWindow(Tell what, const std::vector<std::wstring>& items) {
    const HWND window = FindWindowW(kClassName, nullptr);
    if (!window) return false;
    std::wstring all;
    for (const std::wstring& item : items) all += item + L'\0';
    COPYDATASTRUCT data{static_cast<ULONG_PTR>(what), static_cast<DWORD>(all.size() * sizeof(wchar_t)), all.data()};
    DWORD owner = 0;
    GetWindowThreadProcessId(window, &owner);
    AllowSetForegroundWindow(owner);
    DWORD_PTR taken = 0;
    return SendMessageTimeoutW(window, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&data), SMTO_ABORTIFHUNG, 5000, &taken) && taken;
}

void MainWindow::CloseOpenWindow() {
    if (const HWND window = FindWindowW(kClassName, nullptr)) PostMessageW(window, WM_CLOSE, 0, 0);
}

// From any process of this session, so nothing is done with it that a person should be asked about first.
bool MainWindow::OnTold(const COPYDATASTRUCT& data) {
    const std::wstring all(static_cast<const wchar_t*>(data.lpData), data.cbData / sizeof(wchar_t));
    std::vector<std::wstring> items;
    for (std::size_t from = 0, to; from < all.size(); from = to + 1) {
        to = std::min(all.find(L'\0', from), all.size());
        items.push_back(all.substr(from, to - from));
    }
    if (items.empty()) return false;
    switch (static_cast<Tell>(data.dwData)) {
    case Tell::Offer: Offer({items.begin(), items.end()}); return true;
    case Tell::Open: OpenApp(items.front()); return true;
    default: return false;
    }
}

int MainWindow::Run() {
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        // Alt+letter opens the client-area menu bar (no native menu to do it).
        if (msg.message == WM_SYSCHAR && GetAncestor(msg.hwnd, GA_ROOT) == m_hwnd &&
            m_menu.OpenByMnemonic(m_hwnd, static_cast<wchar_t>(msg.wParam)))
            continue;
        if (m_accel && TranslateAcceleratorW(m_hwnd, m_accel.get(), &msg)) continue;
        if (IsDialogMessageW(m_hwnd, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}

LRESULT CALLBACK MainWindow::Proc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    MainWindow* self = nullptr;
    if (message == WM_NCCREATE) {
        self = static_cast<MainWindow*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);
        self->m_hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<MainWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (message == WM_NCDESTROY) {
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }
    return self ? self->Handle(message, wParam, lParam) : DefWindowProcW(hwnd, message, wParam, lParam);
}

void MainWindow::OnCreate() {
    ApplyBackdrop(m_hwnd);
    m_fonts.Create(GetDpiForWindow(m_hwnd));
    BuildMenus();
    BuildAccelerators();

    // Creation order is the Tab order.
    for (const ButtonSpec& b : kButtons) {
        CreateButton(m_hwnd, static_cast<int>(b.id), b.text ? Text::Get(b.text).c_str() : L"");
        m_looks[b.id] = b.look;
    }
    DescribeButtons();
    m_access.Attach(m_hwnd, *this);  // screen readers (MainWindowAccess.cpp)
    m_log.Create(m_hwnd, kIdLog);
    m_apps.Create(m_hwnd, kIdApps);
    // Files dropped anywhere on the window install in macOS. It runs elevated: the messages of a drop are let through.
    DragAcceptFiles(m_hwnd, TRUE);
    for (const UINT message : {static_cast<UINT>(WM_DROPFILES), static_cast<UINT>(WM_COPYDATA), 0x0049u /* WM_COPYGLOBALDATA */})
        ChangeWindowMessageFilterEx(m_hwnd, message, MSGFLT_ALLOW, nullptr);
    m_logVisible = Settings::ReadDword(L"LogVisible", 0) != 0;
    m_looks[CmdExpand].expanded = m_logVisible;
    ShowWindow(m_log.hwnd(), m_logVisible ? SW_SHOW : SW_HIDE);

    m_store = Vmm::Store::Load();
    RebuildMenus();  // with its folders
    m_tray.Attach(m_hwnd);
    m_tray.Show(Settings::ReadDword(kTraySetting, 1) != 0);
    m_preview.Attach(m_hwnd, WM_APP_PREVIEW);
    m_pictureWatch.Attach(m_hwnd, WM_APP_PICTURE);
    m_wantsPreview = Settings::ReadDword(kPreviewSetting, 0) != 0;
    Setup::Update::Tidy();
    m_newer = Setup::Update::Known();
    m_checks.emplace([hwnd = m_hwnd](Result<std::wstring> version, bool asked) {
        auto told = std::make_unique<Result<std::wstring>>(std::move(version));
        if (PostMessageW(hwnd, WM_APP_UPDATE, asked, reinterpret_cast<LPARAM>(told.get()))) (void)told.release();
    });
    m_watch.emplace([hwnd = m_hwnd] { PostMessageW(hwnd, WM_APP_SETTINGS, 0, 0); });
    FindMachine();
    UpdateControls();
}

LRESULT MainWindow::Handle(UINT message, WPARAM wParam, LPARAM lParam) {
    // The keyboard goes back where it was when the window was left (a dialog, another program),
    // before screen readers are told that the window itself has it.
    if (message == WM_SETFOCUS && m_focusBefore && IsChild(m_hwnd, m_focusBefore) && IsWindowVisible(m_focusBefore) &&
        IsWindowEnabled(m_focusBefore)) {
        SetFocus(m_focusBefore);
        return 0;
    }
    m_tips.Handle(m_hwnd, message, wParam, lParam);  // only watches
    POINT at{};
    if (const TrayIcon::Event event = m_tray.Read(message, wParam, lParam, at); event != TrayIcon::Event::None) {
        if (event == TrayIcon::Event::Open) Reveal();
        else ShowTrayMenu(at);
        return 0;
    }
    if (LRESULT result = 0; m_access.Handle(message, wParam, lParam, result)) return result;
    switch (message) {
    case WM_CREATE:
        OnCreate();
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        Paint();
        return 0;
    case WM_SIZE:
        if (wParam == SIZE_MINIMIZED) return 0;
        Layout();
        Animate();
        return 0;
    case WM_SHOWWINDOW:
        if (wParam) PostMessageW(m_hwnd, WM_TIMER, kAnimationTimer, 0);  // it is visible after this message
        break;
    case WM_ENTERMENULOOP:
        m_menuOpen = true;
        return 0;
    case WM_EXITMENULOOP:
        m_menuOpen = false;
        if (m_menusStale) PostMessageW(m_hwnd, WM_APP_MENUS, 0, 0);
        return 0;
    case WM_APP_MENUS:
        if (m_menusStale) RebuildMenus();
        return 0;
    case WM_GETMINMAXINFO: {
        auto* info = reinterpret_cast<MINMAXINFO*>(lParam);
        // The menus and the buttons beside them.
        const float line = m_menu.Bounds().right + (m_newer.empty() ? 2 : 3) * (ButtonWidth() + m_fonts.F(kGap)) + m_fonts.F(kMargin + kPad);
        // Tall enough for every card's rows, and for the log too while it is open.
        const float height = ContentHeight(false) + (m_logVisible ? kLogMinH + 4 : 0);
        const LONG panel = m_apps.IsOpen() ? m_fonts.S(static_cast<int>(kAppsMinW)) : 0, least = m_fonts.S(560) + panel;
        RECT r{0, 0, std::max<LONG>(least, static_cast<LONG>(std::ceil(line)) + panel), static_cast<LONG>(std::ceil(m_fonts.F(height)))};
        AdjustWindowRectExForDpi(&r, WS_OVERLAPPEDWINDOW, FALSE, 0, m_fonts.dpi());
        info->ptMinTrackSize = {r.right - r.left, r.bottom - r.top};
        return 0;
    }
    case WM_DPICHANGED: {
        m_fonts.Create(HIWORD(wParam));
        m_menu.Remeasure();
        m_log.Relayout();
        m_apps.Relayout();
        const RECT* r = reinterpret_cast<const RECT*>(lParam);
        SetWindowPos(m_hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        Layout();
        RedrawWindow(m_hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
        return 0;
    }
    case WM_DISPLAYCHANGE:
        // Posted: Windows moves the windows off an unplugged screen around this message.
        PostMessageW(m_hwnd, WM_APP_SCREENS_CHANGED, 0, 0);
        return DefWindowProcW(m_hwnd, message, wParam, lParam);
    case WM_APP_SCREENS_CHANGED:
        KeepOnScreen();
        return 0;
    case WM_SETTINGCHANGE:
    case WM_THEMECHANGED:
    case WM_DWMCOMPOSITIONCHANGED:
        if (message == WM_SETTINGCHANGE && wParam == SPI_SETWORKAREA) PostMessageW(m_hwnd, WM_APP_SCREENS_CHANGED, 0, 0);  // the taskbar
        // Windows' light / dark app mode ("ImmersiveColorSet") or high contrast: with "Follow
        // Windows" the palette changes with it, everything else repaints on the same one.
        if (RefreshTheme()) {
            ApplyTheme();
        } else {
            ApplyBackdrop(m_hwnd);
            RedrawWindow(m_hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
        }
        return 0;
    case WM_MOUSEMOVE: {
        if (!m_trackingMouse) {
            TRACKMOUSEEVENT tme{sizeof tme, TME_LEAVE, m_hwnd, 0};
            m_trackingMouse = TrackMouseEvent(&tme) != FALSE;
        }
        if (m_menu.SetHot(m_menu.HitTest({GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)}))) InvalidateRect(m_hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_MOUSELEAVE:
        m_trackingMouse = false;
        if (m_menu.SetHot(-1)) InvalidateRect(m_hwnd, nullptr, FALSE);
        return 0;
    case WM_LBUTTONDOWN: {
        const int index = m_menu.HitTest({GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)});
        if (index >= 0) m_menu.Open(m_hwnd, index, false);
        return 0;
    }
    case WM_SYSCOMMAND:
        if ((wParam & 0xFFF0) == SC_KEYMENU && lParam == 0) {  // Alt alone or F10
            m_menu.Open(m_hwnd, 0, true);
            return 0;
        }
        if ((wParam & 0xFFF0) == SC_KEYMENU && lParam != L' ' && m_menu.OpenByMnemonic(m_hwnd, static_cast<wchar_t>(lParam))) return 0;
        break;
    case WM_MENUSELECT:
        m_menu.OnMenuSelect(wParam, lParam);
        return 0;
    case WM_INITMENUPOPUP:  // every popup (menu bar, size combo, context menus) is updated as it opens
        ApplyMenuState(reinterpret_cast<HMENU>(wParam));
        return 0;
    case WM_MEASUREITEM: {
        auto& mis = *reinterpret_cast<MEASUREITEMSTRUCT*>(lParam);
        if (mis.CtlType == ODT_MENU) m_menu.Measure(mis);
        return TRUE;
    }
    case WM_DRAWITEM: {
        const auto& dis = *reinterpret_cast<const DRAWITEMSTRUCT*>(lParam);
        if (dis.CtlType == ODT_MENU) {
            m_menu.Draw(dis);
        } else if (auto it = m_looks.find(dis.CtlID); it != m_looks.end()) {
            if (dis.CtlID == CmdApps) it->second.glowColor = m_apps.IsOpen() ? std::optional(Color::AccentText) : std::nullopt;
            DrawButton(dis, m_fonts, it->second);
        }
        return TRUE;
    }
    case WM_CONTEXTMENU: {
        const HWND target = reinterpret_cast<HWND>(wParam);
        POINT p{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        if (p.x == -1 && p.y == -1) {  // keyboard: below the focused control
            RECT r{};
            GetWindowRect(target, &r);
            p = {r.left + m_fonts.S(24), r.top + m_fonts.S(24)};
        }
        if (target == m_log.hwnd()) m_menu.TrackContext(m_hwnd, m_logMenu, p);
        return 0;
    }
    case WM_COMMAND:
        OnCommand(LOWORD(wParam));
        return 0;
    case WM_COPYDATA:
        if (OnTold(*reinterpret_cast<const COPYDATASTRUCT*>(lParam))) return TRUE;
        break;
    case WM_DROPFILES:
        m_apps.Dropped(reinterpret_cast<HDROP>(wParam));
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wParam) != WA_INACTIVE) {
            if (m_capabilities) UpdateControls();  // the folder's files may have changed meanwhile
        } else if (const HWND focus = GetFocus(); focus && IsChild(m_hwnd, focus)) {
            m_focusBefore = focus;  // WM_SETFOCUS returns it there
        }
        return DefWindowProcW(m_hwnd, message, wParam, lParam);
    case WM_TIMER:
        if (wParam == kAnimationTimer) {
            const RECT r{static_cast<LONG>(m_progressRect.left) - 1, static_cast<LONG>(m_progressRect.top) - 1,
                         static_cast<LONG>(m_progressRect.right) + 1, static_cast<LONG>(m_progressRect.bottom) + 1};
            InvalidateRect(m_hwnd, &r, FALSE);
            Animate();
        } else if (wParam == kUsbTimer) {
            KillTimer(m_hwnd, kUsbTimer);
            ListUsb();
        }
        return 0;
    case WM_DEVICECHANGE:  // many of them come at once
        if (wParam == DBT_DEVNODES_CHANGED) SetTimer(m_hwnd, kUsbTimer, 300, nullptr);
        return TRUE;
    case WM_APP_REFRESHED:
        OnRefreshed(std::move(*TakeOwned<Vmm::Examined>(lParam)));
        return 0;
    case WM_APP_LINE:
        OnLine(std::move(*TakeOwned<Vmm::MachineProcess::Line>(lParam)));
        return 0;
    case WM_APP_MACHINE_ENDED:
        OnMachineEnded();
        return 0;
    case WM_APP_REPORTED:
        OnReported(*TakeOwned<Result<std::wstring>>(lParam));
        return 0;
    case WM_APP_SETTINGS:
        if (FindMachine()) {  // started from the command line
            UpdateControls();
            StatusFromState();
        } else if (m_memoryNow != MemoryNow()) {  // the machine wrote it a moment after its start
            StatusFromState();
        }
        OnStays();
        return 0;
    case WM_APP_UPDATE:
        OnUpdate(*TakeOwned<Result<std::wstring>>(lParam), wParam != 0);
        return 0;
    case WM_APP_PREVIEW:
        if (m_preview.Refresh()) {
            Layout();
            m_access.ChildrenChanged();
        }
        return 0;
    case WM_APP_PICTURE:
        FollowPicture();
        return 0;
    case WM_APP_OFFERED:
        TakeOffer();
        return 0;
    case WM_CLOSE:
        Close();
        return 0;
    case WM_DESTROY:
        SavePlacement();
        m_watch.reset();
        m_tray.Show(false);
        KillTimer(m_hwnd, kAnimationTimer);
        m_machine.Forget();  // it keeps running; the next window finds it
        m_access.Detach();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(m_hwnd, message, wParam, lParam);
}

}  // namespace WM::Ui
