// WSmacOS © 2026 Marek Wesołowski - wesmar
// The keyboard of Windows, for the new macOS: its shape and its layouts.
#pragma once
#include <string>

namespace WM::Setup {

// The shape, which macOS would ask about: 40 ANSI, 41 ISO, 42 JIS.
int KeyboardShape();

// "Input sources" as com.apple.HIToolbox keeps them, each a property list (an array).
struct InputSources {
    std::string enabled;   // what the person types with in Windows, as far as macOS has the same
    std::string selected;  // the one macOS starts with
};
// Empty strings: Windows has only what macOS has anyway, or nothing that is known here.
InputSources KeyboardLayouts();

}  // namespace WM::Setup
