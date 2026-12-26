// WSmacOS © 2026 Marek Wesołowski - wesmar
// Words over the window of macOS while it is black: from the moment the window is there to the first picture.
#pragma once
#include "support/Handle.h"
#include <atomic>
#include <string>
#include <thread>

namespace WM::Vmm {

class Curtain {
public:
    Curtain(std::wstring title, std::wstring detail, std::wstring hint);  // `hint`: how to get out of the window; empty: nobody is in it
    ~Curtain();

    // Both from any thread, at any time; they do not wait.
    void Raise() { Show(true); }  // macOS starts: the words are there as soon as there is a window
    void Drop() { Show(false); }  // it has a picture

private:
    void Show(bool shown);
    void Run();
    void Place();  // in the middle of the window, in the size of its screen
    static void CALLBACK Moved(HWINEVENTHOOK, DWORD, HWND window, LONG object, LONG child, DWORD, DWORD);

    const std::wstring m_title, m_detail, m_hint;
    const KernelHandle m_change{CreateEventW(nullptr, FALSE, FALSE, nullptr)};
    std::atomic<bool> m_shown = false, m_over = false;
    HWND m_words = nullptr;   // of the thread, like the rest
    RECT m_place{};           // the inside of the window that the words were made for
    std::thread m_thread;
};

}  // namespace WM::Vmm
