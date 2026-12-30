// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "app/Help.h"
#include "support/Config.h"
#include <algorithm>
#include <format>
#include <string_view>

namespace WM::Cli {

std::vector<HelpRow> HelpRows() {
    using Kind = HelpRow::Kind;
    const auto title = [](std::wstring text) { return HelpRow{Kind::Title, {}, std::move(text)}; };
    const auto heading = [](std::wstring text) { return HelpRow{Kind::Heading, {}, std::move(text)}; };
    const auto line = [](std::wstring text) { return HelpRow{Kind::Text, {}, std::move(text)}; };
    const auto command = [](std::wstring name, std::wstring text) { return HelpRow{Kind::Command, std::move(name), std::move(text)}; };
    return {
        title(std::format(L"{} {} - macOS on Hyper-V", Config::kAppTitle, Config::kAppVersion)),
        line(L"Usage: WSmacOS.exe <command> [options]   (no command: the window)"),

        heading(L"Keys in the window with the desktop of macOS"),
        command(
            L"Alt+Enter",
            L"full screen, and back; also in the menu View, and Ctrl+Alt+Enter. With the right Alt key it is Option+Return for macOS, a new "
            L"line in the cell of a table"),
        command(L"Ctrl+Alt+Win", L"gives the keyboard back to Windows until you click into macOS again"),
        command(L"Alt+Tab", L"goes to the other windows of Windows"),
        command(L"Win", L"is Command; Alt is Option, Ctrl is Control"),

        heading(L"Keys in the window of a single program of macOS"),
        command(L"Alt+Enter", L"full screen, and back"),
        command(L"Ctrl", L"is Command: Ctrl+C copies, Ctrl+W closes the window, Ctrl+Q ends the program; in a terminal it stays Control"),
        command(L"Alt", L"the left one alone goes to the menu bar of the program"),
        command(L"Alt+F4", L"closes the window"),

        heading(L"Installation"),
        command(L"check", L"whether this computer can run macOS, and what is missing"),
        command(L"usb [number]", L"the USB devices that macOS can have, * marks those it gets; with a number: give it that one, or take it back"),
        command(
            L"cards",
            L"the graphics cards, a line each: * the one macOS draws on, + one that could be used, - the others; then its number, name, "
            L"Vulkan version, kind, and all that it lacks"),
        command(
            L"install --user <name> --password <password>",
            L"load macOS from Apple's servers and install it; needs nobody at the keyboard. Installing macOS means that you accept Apple's licence "
            L"agreement. The password \"-\" is read from the standard input"),
        command(L"--full-name <name>", L"install: the full name of the user"),
        command(L"--no-auto-login", L"install: macOS asks for the password at each start"),
        command(L"--folder <folder>", L"install: where the virtual machine is kept"),
        command(L"--disk-size <GB>", L"install: the most that macOS may use of the drive (256)"),
        command(L"--window", L"install: show the picture of the virtual machine meanwhile"),
        command(L"--serial, --board, --uuid, --mac", L"install: the numbers of a Mac of your own, see identity"),
        command(L"--keep-files", L"install: keep what was loaded from Apple"),

        command(L"uninstall --yes", L"delete macOS with everything in it, and what an installation left; the program stays"),
        command(L"move <folder>", L"take macOS, while it is off, to another folder, also on another drive; the settings follow"),
        command(L"disk [GB]", L"how much of the drive macOS uses, and how much it may use at most; with a number: that much from now on"),
        command(
            L"identity",
            L"the serial numbers, the UUID and the network address of this Mac. They were made by chance on this computer and belong to no other Mac"),
        command(
            L"identity --serial <number> --board <number> --uuid <uuid> --mac <address>",
            L"give it, while it is off, the numbers of a Mac of your own instead, all or some of them; the ones before are shown, to go back. The uuid is the \"system-id\" of that Mac. An installed macOS "
            L"takes a new uuid for another computer: sign out of the Apple account before, and in again afterwards"),

        command(
            L"update [--yes]",
            L"whether there is a newer WSmacOS; --yes: load it and start its Setup, which replaces this program and opens it again. macOS stays as it is"),

        heading(L"macOS"),
        command(
            L"start [--no-window] [--recovery]",
            L"start the macOS that is installed; with its window hidden until \"Show macOS\", for work with \"shell\"; or its Recovery"),
        command(L"start --in-background", L"start macOS with nothing but the icon in the notification area, as the menu does it when you log in to Windows"),
        command(L"stop [--now]", L"ask macOS to turn off: programs with unsaved work ask first; --now cuts the power of the machine. Returns when it is off"),
        command(
            L"shell [--root] [command]",
            L"run a command of macOS here, or a shell to type in, as the user of macOS or as root; its exit code is that of the "
            L"command"),
        command(L"type <script>", L"type and click in the running machine (see --type); the seconds count from now"),
        command(L"picture", L"ask the running machine to save its picture (see --frame)"),

        heading(L"Applications of macOS, while it runs"),
        command(L"apps", L"list them: identifier, version, name; * marks those that are not a part of macOS"),
        command(
            L"open-app [--apart | --start] <application>",
            L"open one on the desktop of macOS, by its name or identifier; or an address of the web; --apart: its windows "
            L"become windows of Windows; --start: these too, and macOS is started for it when it is off"),
        command(
            L"install-app [--trust] <file> ...",
            L"install from a disk image, an archive or an installer package (.dmg, .zip, .pkg ...); --trust: also "
            L"what macOS warns of"),
        command(L"remove-app <application>", L"move one to the Trash of macOS"),

        heading(L"A machine of your own"),
        command(L"run --disk <vhdx> ...", L"start a virtual machine from these disks; the first one boots"),
        command(L"--memory <MB>", L"run, install: the memory of the virtual machine (half of the computer's less 2 GB, at most 16 GB)"),
        command(L"--cpus <number>", L"run, install: its virtual processors (half of the computer's, 2 to 8)"),
        command(L"--card <number>", L"the graphics card, as \"cards\" lists it"),
        command(L"--graphics <dll>", L"the graphics library (WSmacOS.dll next to WSmacOS.exe)"),
        command(L"--size <W>x<H>", L"the size of the picture at the start (1920x1080)"),
        command(L"--no-window", L"keep the picture in memory only"),
        command(L"--no-network", L"without a network adapter"),
        command(L"--no-clipboard", L"Windows and macOS each keep a clipboard of their own"),
        command(L"--no-camera", L"macOS does not see the cameras of Windows"),
        command(L"--no-microphone", L"macOS records silence instead of the microphone of Windows"),
        command(L"--no-location", L"macOS does not learn where this computer is"),
        command(L"--no-notifications", L"the notifications of macOS stay in macOS"),
        command(L"--card-readers", L"macOS sees the smart card and NFC readers of Windows"),
        command(L"--bluetooth", L"macOS uses the Bluetooth of Windows, if its boot disk was made for that"),
        command(L"--share <folder>", L"show this folder in macOS, under \"My Shared Files\"; may be repeated"),
        command(L"--share-read-only <folder>", L"the same, but macOS cannot change anything there"),
        command(L"--state <vmgs>", L"keep the UEFI variables of macOS in this file"),

        heading(L"Tests of a machine"),
        command(L"--time <seconds>", L"turn the virtual machine off after this time"),
        command(L"--frame <bmp>", L"save the last picture, and the current one at each \"picture\""),
        command(L"--serial <file>", L"write what macOS sends to its serial port (boot argument serial=3)"),
        command(
            L"--type <script>",
            L"type text: \"<second>:<text>;...\", | is Return, ^x is Command+Shift+X; \"<second>@<x>,<y>\" clicks there, in thousandths of "
            L"the picture"),
        command(L"--script <file>", L"run this shell script in macOS as root, as soon as macOS answers"),

        heading(L"Files of Apple and boot disks"),
        command(L"download <folder>", L"load the newest macOS installer and its Recovery from Apple's servers"),
        command(L"media <pkg> <vhd>", L"write the application inside InstallAssistant.pkg to a disk for macOS"),

        heading(L"Translations"),
        command(L"lng-export <file>", L"write the English strings (start of a translation)"),
        command(L"lng-check [file]", L"coverage and placeholder check of language files"),

        heading(L"This program"),
        command(
            L"report [place]",
            L"collect what is needed to find a fault, in a ZIP file on the desktop: logs, facts about this computer, its graphics card and Windows, "
            L"and what macOS says while it runs. Names and addresses are taken out; nothing is sent. The place is a folder or a .zip file"),
        command(L"--version", L"print the version"),
        command(L"--help", L"this list"),

        line(L"Exit codes: 0 done, 1 failed, 2 wrong usage, 3 this computer cannot run it"),
    };
}

namespace {

// Greedy word wrap into lines of at most `width` characters; a longer word gets a line of its own.
std::vector<std::wstring_view> WrapWords(std::wstring_view text, std::size_t width) {
    std::vector<std::wstring_view> lines;
    std::size_t start = 0;
    while (true) {
        while (start < text.size() && text[start] == L' ') ++start;
        if (start >= text.size()) break;
        std::size_t end = start, next = start;
        while (true) {
            const std::size_t space = text.find(L' ', next);
            const std::size_t wordEnd = space == std::wstring_view::npos ? text.size() : space;
            if (wordEnd - start > width && end > start) break;  // the word goes to the next line
            end = wordEnd;
            if (space == std::wstring_view::npos || wordEnd - start > width) break;
            next = space + 1;
        }
        lines.push_back(text.substr(start, end - start));
        start = end;
    }
    return lines;
}

// A wrapped line justified to `width`: its spaces spread out, the left gaps taking the extra ones.
// A line of one word stays as it is.
std::wstring Justify(std::wstring_view line, std::size_t width) {
    std::vector<std::wstring_view> words;
    std::size_t letters = 0;
    for (std::size_t i = 0; i < line.size();) {
        const std::size_t end = std::min(line.find(L' ', i), line.size());
        if (end > i) {
            words.push_back(line.substr(i, end - i));
            letters += end - i;
        }
        i = end + 1;
    }
    if (words.size() < 2 || letters + words.size() - 1 >= width) return std::wstring(line);
    const std::size_t gaps = words.size() - 1, spaces = width - letters;
    std::wstring out;
    for (std::size_t i = 0; i < words.size(); ++i) {
        out.append(words[i]);
        if (i < gaps) out.append(spaces / gaps + (i < spaces % gaps ? 1 : 0), L' ');
    }
    return out;
}

}  // namespace

std::wstring HelpText(int width, bool color) {
    // The descriptions start at one column whatever the width; the last column of a console stays
    // empty, so the console never wraps a line on its own and breaks the indent.
    constexpr std::size_t kIndent = 2, kColumn = 28;
    const std::size_t columns = static_cast<std::size_t>(std::clamp(width, 40, 120)) - 1;
    const bool narrow = columns < 72;  // descriptions always below their command
    const std::size_t at = narrow ? kIndent + 4 : kColumn;
    const std::wstring_view reset = color ? L"\x1b[0m" : L"", bold = color ? L"\x1b[1m" : L"";
    const std::wstring_view name = color ? L"\x1b[38;2;77;163;255m" : L"";   // the blue of the window
    const std::wstring_view args = color ? L"\x1b[38;2;150;185;225m" : L"";  // the arguments, dimmer
    std::wstring out;
    for (const HelpRow& row : HelpRows()) {
        switch (row.kind) {
        case HelpRow::Kind::Title:
            out.append(bold).append(row.text).append(reset).append(L"\n");
            break;
        case HelpRow::Kind::Heading:
            out.append(L"\n").append(bold).append(row.text).append(L":").append(reset).append(L"\n");
            break;
        case HelpRow::Kind::Text:
            out.append(L"\n");
            for (std::wstring_view part : WrapWords(row.text, columns)) out.append(part).append(L"\n");
            break;
        case HelpRow::Kind::Command: {
            const std::size_t split = std::min(row.command.find(L' '), row.command.size());
            out.append(kIndent, L' ').append(name).append(row.command, 0, split);
            out.append(args).append(row.command, split).append(reset);
            // The description is justified, all but its last line.
            const std::vector<std::wstring_view> lines = WrapWords(row.text, columns - at);
            const auto shown = [&](std::size_t i) {
                return i + 1 < lines.size() ? Justify(lines[i], columns - at) : std::wstring(lines[i]);
            };
            std::size_t i = 0;
            const std::size_t used = kIndent + row.command.size();
            if (!narrow && used + 2 <= at && !lines.empty()) {  // room beside the command
                out.append(at - used, L' ').append(shown(0));
                i = 1;
            }
            out.append(L"\n");
            for (; i < lines.size(); ++i) out.append(at, L' ').append(shown(i)).append(L"\n");
            break;
        }
        }
    }
    return out;
}

}  // namespace WM::Cli
