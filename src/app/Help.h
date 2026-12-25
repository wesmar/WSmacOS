// WSmacOS © 2026 Marek Wesołowski - wesmar
// The help of the command line: one list, shown on a console and in the window. Always English, as the commands are.
#pragma once
#include <string>
#include <vector>

namespace WM::Cli {

struct HelpRow {
    enum class Kind { Title, Heading, Command, Text };
    Kind kind;
    std::wstring command;  // Command: the command with its arguments
    std::wstring text;     // the description of a Command, or the line itself
};
std::vector<HelpRow> HelpRows();

// The help laid out for `width` columns. With `color`, VT colours: commands in the blue of the window, their arguments
// dimmer, headings bold. The descriptions are justified and start at one column at any width; a command too long for it
// gets its description on the lines below.
std::wstring HelpText(int width = 100, bool color = false);

}  // namespace WM::Cli
