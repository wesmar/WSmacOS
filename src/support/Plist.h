// WSmacOS © 2026 Marek Wesołowski - wesmar
// Reads Apple's property lists in their XML form.
#pragma once
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace WM {

struct Plist {
    std::vector<std::pair<std::string, Plist>> items;  // of a dictionary; in an array the keys are empty
    std::string text;                                  // of anything else, UTF-8

    // Broken text ends the reading early: what is missing is not found.
    static Plist Parse(std::string_view xml);
    // An empty value when there is no such key.
    [[nodiscard]] const Plist& operator[](std::string_view key) const;
};

}  // namespace WM
