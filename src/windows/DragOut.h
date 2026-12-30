// WSmacOS © 2026 Marek Wesołowski - wesmar
// Files of macOS that the person drags out of a window here into a program of Windows. macOS says which files it has under
// the mouse. Once the mouse is over something that is not macOS, Windows drags them too, and macOS holds them where they left
// it. So whoever comes back goes on there as if nothing had been. Where they are let go in Windows, macOS is told to give its
// drag up, and the program there gets them: copies always, they never leave macOS.
#pragma once
#include "bridges/MacFiles.h"
#include "support/Handle.h"
#include <Windows.h>
#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct IDataObject;

namespace WM::Windows {

class DragOut {
public:
    enum class End { Back, BackLetGo, Over };  // over macOS again, with the button down or up; or it is over

    DragOut(Bridges::MacFiles files, std::function<void(std::uint16_t usage, bool down)> key, LogFn log);
    ~DragOut();
    DragOut(const DragOut&) = delete;
    DragOut& operator=(const DragOut&) = delete;

    void Has(std::vector<std::wstring> files);  // macOS says what is under the mouse
    void Nothing() noexcept { m_has = false; }  // the button went down or up
    [[nodiscard]] bool Carrying() const noexcept { return m_has && !m_under; }

    // On the thread of the window that has the mouse, with the button down. `home`: whether macOS goes on over this window.
    // After Over macOS still has its button down: it is to come up a moment later, see kGiveUpMs.
    End Go(const std::function<bool(HWND)>& home);
    void GiveUp();  // the same for files that were let go before Windows had them
    static constexpr UINT kGiveUpMs = 80;  // until macOS has given its drag up. Before that it would let the files go where they are

private:
    class Source;
    bool Bring(IDataObject& data);  // the files are let go: they have to be there now

    const std::function<void(std::uint16_t, bool)> m_key;
    LogFn m_log;
    std::atomic<bool> m_has = false, m_under = false;
    std::mutex m_lock;                  // of the next two
    std::vector<std::wstring> m_files;  // of macOS
    std::vector<std::wstring> m_places; // of the same files in Windows; empty: not known (yet), or not there
    KernelHandle m_found, m_end;        // m_places is as good as it gets; nobody waits any more
    Bridges::MacFiles m_macFiles;       // of the thread that is in Go, or looks for them
    std::jthread m_finder;
};

}  // namespace WM::Windows
