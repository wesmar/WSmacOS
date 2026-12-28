// WSmacOS © 2026 Marek Wesołowski - wesmar
// One macOS virtual machine: its Hyper-V configuration, our devices and its life from start to end.
#pragma once
#include "guest/Commands.h"
#include "input/Typist.h"
#include "share/FolderDevice.h"
#include "support/Common.h"
#include <Windows.h>
#include <cstdint>
#include <functional>
#include <stop_token>
#include <string>
#include <vector>

namespace WM::Vmm {

// What the person is asked while macOS runs; yes is the deed, no leaves everything as it is.
enum class Question {
    Cut,    // macOS does not answer: cut its power?
    Break,  // the window of an installation was closed: break it off?
    Lost,   // the graphics card is gone and the picture stands still: restart macOS?
    Stays,  // a program of macOS, which `farewell` has named, did not end, and macOS stays on: turn it off anyway?
};

// What macOS shares with Windows. It can change while macOS runs.
struct Shared {
    std::vector<Share::Wanted> folders;  // of Windows, that macOS sees
    bool clipboard = true;               // one for both
    bool drive = false;                  // the files of macOS have a drive letter in Windows
    bool camera = true, cards = false;   // the cameras and the smart card readers of Windows, as USB devices
    bool microphone = true;              // that of Windows; without it macOS records silence
    bool location = true;                // where Windows is, for the Location Services of macOS
    bool notices = true;                 // the notifications of macOS come in Windows, too
    bool bluetooth = false;              // that of Windows, as a USB adapter, from a start of macOS to its end
    std::vector<std::wstring> usb;       // the USB devices that Windows gives away, Usb::Found::id
};

struct Settings {
    std::vector<std::wstring> disks;  // full paths; the machine boots from the first one
    std::uint32_t memoryMb = 8192, wantedMb = 0;  // the latter when the user chose more than Windows can give now
    std::uint32_t processors = 4;
    std::wstring library;  // full path of the graphics library
    std::wstring card;     // the graphics card, Gpu::Card::id; empty: the library chooses
    bool window = true;
    std::uint16_t width = 1920, height = 1080;  // of the picture at the start; the window makes it smaller where the screen is
    bool network = true;
    std::wstring mac;  // its address, 00-15-5D-01-02-03; empty: a new one
    std::uint32_t seconds = 0;  // turn the machine off after this time; 0 = never
    std::wstring frame;         // save the picture here (BMP): the last one, and when asked
    std::wstring guestState;    // the UEFI variables (.vmgs), made when missing; empty: forgotten at the end
    std::wstring serial;        // the guest's serial port, written to this file; empty: there is no port, unless the kernel talks
    Shared shared;
    std::function<bool()> bluetooth;  // whether this start of macOS was prepared for Bluetooth; empty: as in `shared`
    std::function<Shared()> sharing;  // asked again whenever a setting of the user has changed; empty: it stays as it is
    std::vector<Input::TypedStep> typing;  // typed on the keyboard after the first start
    std::string script;  // for a shell of root in macOS, as soon as macOS answers for the first time
    bool scriptAlways = false;  // and after every restart
    std::wstring open;          // an application (its windows alone) or an address, once somebody is logged in
    std::function<void(std::string_view line)> heard;  // what it writes; called by a thread of its own
    std::function<bool()> keeps;            // whether macOS runs on when its window is closed; empty: no
    std::function<Result<>()> restarting;   // makes the boot disk anew when macOS restarts
    std::function<bool()> asked;            // whether the last run was only the boot loader, which wants another start prepared
    std::function<std::wstring()> trouble;  // why the boot loader could not start macOS; empty: it did
    std::function<bool()> uncertain;  // whether this start may fail without a word: then macOS has some minutes to answer, and restarts after that
    std::function<bool()> talks;      // whether the kernel of the next run writes its messages to the serial port: they go to the log
    Guest::Commands::GreetedFn greeted;  // at each start of macOS, as soon as it answers
    bool installing = false;  // there is no macOS yet that could turn itself off
    std::filesystem::path folder;       // of the machine
    std::filesystem::path windowAgent;  // the program for macOS that hands out single windows; empty: they stay on its desktop
    Guest::Commands::FarewellFn farewell;
    // Puts a question to the person, by a thread of its own; it is over when a stop is requested. Without it
    // the answer is yes.
    std::function<bool(Question question, std::stop_token over)> ask;
};

// What others may want of a running machine, each an event; nullptr: nobody does.
struct Requests {
    HANDLE turnOff = nullptr;  // auto-reset: macOS turns off as by its Apple menu, its programs may ask about unsaved work
    HANDLE cut = nullptr;      // the power is cut
    HANDLE picture = nullptr;  // auto-reset: the current picture is saved to Settings::frame
    HANDLE pace = nullptr;     // auto-reset: the graphics write their counts into the log (GraphicsDevice::WriteCounts), then
    HANDLE paced = nullptr;    // auto-reset: this one is set
};

struct Outcome {
    enum class End { Guest, Window, Stop, Time } end = End::Guest;
    std::uint64_t raised = 0, delivered = 0, refused = 0, keysSent = 0, keysTaken = 0, framesPlayed = 0, framesRecorded = 0;
    std::uint32_t restarts = 0;
    bool clean = true;  // false: the graphics library still has threads at work, end the process at once
    bool lost = false;  // because the graphics card was lost
    bool again = false;  // the graphics card was lost and the person wants macOS back: only a new process gets the card again
    std::wstring open;   // then: the application whose windows were in front, when there was no other window
};

// Runs the machine until macOS turns off, its power is cut or the time is over. A restart of the guest
// is a new machine with the same devices, the window stays open. The calling thread waits on events only.
Result<Outcome> Run(Settings settings, const Requests& requests, const LogFn& log);

}  // namespace WM::Vmm
