// WSmacOS © 2026 Marek Wesołowski - wesmar
// The apps panel: a card beside the others, at the window's right (the window grows for it), lists the
// applications of macOS - the ones the user installed (blue) apart from those that came with it. Open,
// move to the Trash, show in Finder, a desktop shortcut, the identifier; disk images, installer packages
// and archives dropped on the panel (or chosen from its drop area) install.
//
// The list and the icons are kept beside the machine: a look without a running macOS shows them as they
// were the last time. Opening an application or installing one starts macOS. Typing filters the list;
// Enter opens, Delete moves to the Trash, Esc clears the filter or closes the panel.
#pragma once
#include "apps/MacApps.h"
#include "gui/Theme.h"
#include "gui/Tooltip.h"
#include "gui/Widgets.h"
#include "support/Common.h"
#include <Windows.h>
#include <shellapi.h>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace WM::Ui {

enum class AppAction { Open, Desktop, Remove, Finder, Shortcut, CopyName, Refresh };

class AppsPanel : private Access::Content {
public:
    struct Hooks {
        std::function<void(Level, const std::wstring&)> log;  // into the window's log and status line
        std::function<void()> pick;                           // the window's dialog for a file to install
        std::function<void(POINT screen)> menu;               // the window's context menu for the selected app
        std::function<void(bool open)> toggled;               // the panel opened or closed
        std::function<std::filesystem::path()> machine;       // its folder
        std::function<bool()> running;                        // whether macOS runs, or starts
        // Starts macOS, and opens this in it when it is not empty. False: it cannot start now.
        std::function<bool(const std::wstring& open)> start;
    };

    AppsPanel(const Fonts& fonts, Hooks hooks);
    ~AppsPanel();
    AppsPanel(const AppsPanel&) = delete;
    AppsPanel& operator=(const AppsPanel&) = delete;

    HWND Create(HWND parent, int id);
    [[nodiscard]] HWND hwnd() const noexcept { return m_hwnd; }

    [[nodiscard]] bool IsOpen() const noexcept { return m_open; }
    void Open(bool open);          // shows it (and reads the apps) or hides it
    void Place(const RECT& area);  // where it stands in the parent while open
    void Relayout();               // DPI, language or theme changed
    void Install(std::vector<std::filesystem::path> files);
    void Dropped(HDROP drop);      // the same, and frees it
    void Renew() { if (!m_loading && m_hooks.running()) Reload(); }  // the list that is kept, also while closed
    void OpenApp(const std::wstring& id);  // in a macOS that runs, or starts
    void OnAnswers();              // macOS listens now
    void OnEnded();                // and now it is off
    void ListInStart();            // the Start menu holds what the list does, or nothing (Apps::InStart)

    [[nodiscard]] bool Can(AppAction action) const;  // for the selected app
    void Run(AppAction action);

private:
    struct App {
        Apps::App app;
        std::vector<std::uint8_t> icon;  // premultiplied BGRA, iconPx square
        int iconPx = 0;                  // 0 = no icon
        std::wstring busy;               // an action in progress ("Moving to the Trash…")
    };
    struct Loaded;    // a load's result, from its worker
    struct Managed;   // of an application
    struct Progress;  // of an installation
    struct Finished;
    struct Trust;     // a question of its worker
    struct Row {
        int section = -1;      // >= 0: a section's header (0 the user's, 1 those of macOS)
        std::size_t app = 0;   // the app; for a header, how many apps the section shows
        float top = 0, height = 0;
    };
    enum class Hit { None, Row, Open, Remove, More, Refresh, Close, Search, Drop };
    struct HitResult {
        Hit what = Hit::None;
        std::size_t row = 0;
    };

    static LRESULT CALLBACK Proc(HWND, UINT, WPARAM, LPARAM);
    LRESULT Handle(UINT, WPARAM, LPARAM);

    // The apps
    void Reload();
    void Load();
    void OnLoaded(std::unique_ptr<Loaded> loaded);
    [[nodiscard]] bool Matches(const App& app) const;
    void BuildRows();
    [[nodiscard]] const App* Selected() const;
    void Select(std::ptrdiff_t index, bool ensureVisible);
    void Move(int steps);
    void FilterChanged();
    void Paste();
    void Manage(AppAction action, const Apps::App& app);
    void OnManaged(const Managed& done);
    void InstallNext();
    void OnFinished(const Finished& done);
    [[nodiscard]] bool Trusted(const Trust& question) const;
    void Log(Level level, const std::wstring& text) const { if (m_hooks.log) m_hooks.log(level, text); }

    // Layout and painting
    [[nodiscard]] std::wstring NoteText() const;
    [[nodiscard]] std::wstring DropText() const;
    [[nodiscard]] std::wstring EmptyText() const;
    void LayoutParts();
    [[nodiscard]] RECT ListRect() const;
    [[nodiscard]] float RowTop(std::size_t index) const;
    [[nodiscard]] D2D1_RECT_F ActionRect(float rowTop, float rowHeight, int slot) const;  // slot 0 = rightmost
    [[nodiscard]] HitResult HitTest(POINT p) const;
    void Paint();
    void PaintRow(Canvas& c, std::size_t index);
    void PaintDrop(Canvas& c);

    // Screen readers: the header, the search field, the list with its sections, the drop area.
    void AccessElements(std::vector<Access::Element>& out) override;
    int AccessFocus() override;
    void AccessAction(int id, Access::Action action, const std::wstring& value) override;
    [[nodiscard]] std::vector<int> AppIds() const;               // each app's id, from its identifier
    [[nodiscard]] std::ptrdiff_t RowOfApp(std::size_t app) const;  // -1: filtered out
    void ShowMenu(std::size_t row);                               // the app's menu at its "More" button

    const Fonts& m_fonts;
    Tooltip m_tips{m_fonts};  // identifiers and names cut short
    Hooks m_hooks;
    HWND m_hwnd = nullptr, m_parent = nullptr;
    RECT m_area{};  // where it stands while open (parent client coordinates)
    bool m_open = false;

    std::vector<App> m_apps;  // sorted by name
    std::vector<Row> m_rows;  // what the list shows: sections and the apps matching the filter
    bool m_loading = false, m_loaded = false;
    bool m_reloadPending = false;  // asked again while a load ran
    bool m_managing = false;       // an application goes to the Trash (one at a time)
    int m_iconPx = 0;
    std::uint64_t m_generation = 0;  // results of an older load are dropped

    std::deque<std::filesystem::path> m_waiting;  // to install, one after the other
    std::deque<std::wstring> m_opensNext;         // applications to open, by their identifiers, as soon as m_manager is free
    std::wstring m_installing;                    // the name of the file; empty: none
    Apps::Step m_step{};
    double m_part = -1;

    std::wstring m_filter;
    bool m_focused = false;
    std::ptrdiff_t m_selected = -1;  // index into m_rows (an app's row)
    HitResult m_hot;
    bool m_tracking = false;
    Scroller m_scroll;

    // Parts, client coordinates
    D2D1_RECT_F m_header{}, m_refresh{}, m_close{}, m_search{}, m_note{}, m_list{}, m_drop{};
    Access::Window m_access;
    std::jthread m_loader, m_manager, m_installer, m_lister;  // end first
};

}  // namespace WM::Ui
