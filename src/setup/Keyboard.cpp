// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "setup/Keyboard.h"
#include "support/Common.h"
#include <Windows.h>
#include <algorithm>
#include <cstdint>
#include <format>
#include <iterator>
#include <string_view>
#include <vector>

namespace WM::Setup {
namespace {

// Found by comparing the characters of all keys in every layout of Windows with those of every layout of macOS 26: these
// write the same letters, and nearly always the same signs with AltGr too.
struct Layout {
    std::uint32_t windows;  // its number in the registry of Windows
    std::int16_t macos;
    std::string_view name;
    bool latin = true;  // false: names and passwords need another one
};
constexpr Layout kLayouts[] = {
    {0x409, 0, "U.S."},
    {0x401, -17921, "Arabic PC", false}, {0x402, 19528, "Bulgarian", false}, {0x405, -14193, "Czech"}, {0x406, 9, "Danish"},
    {0x407, -18133, "German-DIN-2137"}, {0x408, -18944, "Greek", false}, {0x40a, 87, "Spanish - ISO"}, {0x40b, 17, "Finnish"},
    {0x40c, 60, "French-PC"}, {0x40d, -18433, "Hebrew-PC", false}, {0x40e, 30763, "Hungarian"}, {0x40f, -21, "Icelandic"},
    {0x410, 223, "Italian - Pro"}, {0x414, 12, "Norwegian"}, {0x415, 30788, "Polish Pro"}, {0x416, 128, "Brazilian-ABNT2"},
    {0x419, 19458, "RussianWin", false}, {0x41a, -69, "Croatian-PC"}, {0x41b, -11013, "Slovak"}, {0x41c, -31882, "Albanian"},
    {0x41d, 7, "Swedish - Pro"}, {0x41e, -26624, "Thai", false}, {0x41f, -36, "Turkish-QWERTY-PC"}, {0x422, -2354, "Ukrainian-PC", false},
    {0x423, 19517, "Byelorussian", false}, {0x424, -69, "Croatian-PC"}, {0x425, 30764, "Estonian"}, {0x428, 19460, "Tajik-Cyrillic", false},
    {0x42a, -31232, "Vietnamese"}, {0x42c, -49, "Azeri"}, {0x42f, 19523, "Macedonian", false}, {0x438, -47, "Faroese"}, {0x43a, -501, "Maltese"},
    {0x43f, -19501, "Kazakh", false}, {0x440, 19459, "Kyrgyz-Cyrillic", false}, {0x442, 15228, "Turkmen"},
    {0x450, -2276, "Mongolian-Cyrillic", false}, {0x452, 250, "British-PC"}, {0x46e, 18, "Swiss French"}, {0x807, 19, "Swiss German"},
    {0x809, 250, "British-PC"}, {0x80a, 89, "Latin American"}, {0x80c, 6, "Belgian"}, {0x813, 6, "Belgian"}, {0x816, 10, "Portuguese"},
    {0x81a, -69, "Croatian-PC"}, {0x843, 19461, "Uzbek-Cyrillic", false}, {0xc0c, 80, "Canadian - CSA"}, {0xc1a, 19521, "Serbian", false},
    {0x1009, -19336, "CanadianFrench-PC"}, {0x100c, 18, "Swiss French"}, {0x1809, 50, "Irish"}, {0x10405, 30778, "Czech-QWERTY"},
    {0x10407, -18133, "German-DIN-2137"}, {0x10409, 16300, "Dvorak"}, {0x1040c, 60, "French-PC"}, {0x1040e, 30767, "Hungarian-QWERTY"},
    {0x10410, 223, "Italian - Pro"}, {0x10415, 30762, "Polish"}, {0x10416, 128, "Brazilian-ABNT2"}, {0x10418, -38, "Romanian-Standard"},
    {0x1041b, 30779, "Slovak-QWERTY"}, {0x1041e, -24616, "Thai-PattaChote", false}, {0x1041f, -5482, "Turkish-Standard"}, {0x10426, 30765, "Latvian"},
    {0x10427, 30761, "Lithuanian"}, {0x1042f, 19523, "Macedonian", false}, {0x1043a, -501, "Maltese"}, {0x1080c, 6, "Belgian"},
    {0x11009, 80, "Canadian - CSA"}, {0x20407, -18133, "German-DIN-2137"}, {0x20409, 15000, "USInternational-PC"},
    {0x2040d, -18433, "Hebrew-PC", false}, {0x20418, -39, "Romanian"}, {0x2041e, -26624, "Thai", false}, {0x20422, -2354, "Ukrainian-PC", false},
    {0x20426, 30765, "Latvian"}, {0x20427, 30766, "Lithuanian-LST1582"}, {0x30401, -17921, "Arabic PC", false}, {0x30402, 19528, "Bulgarian", false},
    {0x30407, -18133, "German-DIN-2137"}, {0x30409, 16302, "Dvorak - Left"}, {0x3040d, -18433, "Hebrew-PC", false},
    {0x3041e, -24616, "Thai-PattaChote", false}, {0x40402, 19529, "Bulgarian - Phonetic", false}, {0x40409, 16303, "Dvorak - Right"},
    {0x50429, -2901, "Persian-ISIRI 2901", false}, {0x60408, -18944, "Greek", false}, {0x60409, 12825, "Colemak"},
};
constexpr const Layout& kFirst = kLayouts[0];  // macOS has it always

// The languages that are written with an input method, by the layouts Windows gives them.
struct Method {
    std::uint32_t windows;
    std::string_view bundle, mode;
};
constexpr Method kMethods[] = {
    {0x404, "com.apple.inputmethod.TCIM", "com.apple.inputmethod.TCIM.Zhuyin"},
    {0xC04, "com.apple.inputmethod.TCIM", "com.apple.inputmethod.TCIM.Cangjie"},
    {0x1404, "com.apple.inputmethod.TCIM", "com.apple.inputmethod.TCIM.Cangjie"},
    {0x804, "com.apple.inputmethod.SCIM", "com.apple.inputmethod.SCIM.ITABC"},
    {0x1004, "com.apple.inputmethod.SCIM", "com.apple.inputmethod.SCIM.ITABC"},
    {0x411, "com.apple.inputmethod.Kotoeri.RomajiTyping", "com.apple.inputmethod.Japanese"},
    {0x412, "com.apple.inputmethod.Korean", "com.apple.inputmethod.Korean.2SetKorean"},
};

// The number of a layout in the registry. A handle has it in its upper half, or there the "Layout Id" of one that is not the
// first of its language.
std::uint32_t Number(HKL handle) {
    const std::uint32_t value = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(handle)), upper = value >> 16;
    if ((upper & 0xF000) != 0xF000) return upper;
    const std::wstring wanted = std::format(L"{:04x}", upper & 0xFFF);
    HKEY raw = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\Keyboard Layouts", 0, KEY_READ, &raw) != ERROR_SUCCESS) return 0;
    std::uint32_t found = 0;
    wchar_t name[16];
    for (DWORD i = 0, length = 16; !found && RegEnumKeyExW(raw, i, name, &length, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS; ++i, length = 16) {
        wchar_t id[16]{};
        DWORD size = sizeof(id);
        if (RegGetValueW(raw, name, L"Layout Id", RRF_RT_REG_SZ, nullptr, id, &size) == ERROR_SUCCESS && _wcsicmp(id, wanted.c_str()) == 0)
            found = std::wcstoul(name, nullptr, 16);
    }
    RegCloseKey(raw);
    return found;
}

std::string Entry(const Layout& layout) {
    return std::format("<dict><key>InputSourceKind</key><string>Keyboard Layout</string><key>KeyboardLayout ID</key><integer>{}</integer>"
                       "<key>KeyboardLayout Name</key><string>{}</string></dict>", layout.macos, layout.name);
}

std::string Entry(const Method& method) {
    return std::format(
        "<dict><key>Bundle ID</key><string>{0}</string><key>InputSourceKind</key><string>Keyboard Input Method</string></dict>"
        "<dict><key>Bundle ID</key><string>{0}</string><key>Input Mode</key><string>{1}</string><key>InputSourceKind</key><string>Input Mode</string></dict>",
        method.bundle, method.mode);
}

HKL DefaultLayout() {
    HKL layout = nullptr;
    return SystemParametersInfoW(SPI_GETDEFAULTINPUTLANG, 0, &layout, 0) ? layout : nullptr;
}

}  // namespace

// Windows does not know the shape either, but a layout made for an ISO keyboard has a character of its own on the key
// it has more, beside the left Shift.
int KeyboardShape() {
    constexpr int kJapanese = 7;
    constexpr UINT kOnlyLook = 4, kBackslash = 0x2B, kBesideShift = 0x56;  // scan codes
    if (GetKeyboardType(0) == kJapanese) return 42;
    const HKL layout = DefaultLayout();
    if (!layout) return 40;
    const auto character = [layout](UINT key) {
        const BYTE none[256]{};
        wchar_t text[8]{};
        const UINT virtualKey = MapVirtualKeyExW(key, MAPVK_VSC_TO_VK_EX, layout);
        const int written = ToUnicodeEx(virtualKey, key, none, text, static_cast<int>(std::size(text)), kOnlyLook, layout);
        return written ? text[0] : L'\0';
    };
    const wchar_t extra = character(kBesideShift);
    // Ukrainian has a letter there and is written on ANSI keyboards.
    return extra && extra < 0x100 && extra != character(kBackslash) ? 41 : 40;
}

InputSources KeyboardLayouts() {
    std::vector<HKL> handles{DefaultLayout()};  // the first one is what macOS starts with
    if (const int count = GetKeyboardLayoutList(0, nullptr); count > 0) {
        handles.resize(1 + static_cast<std::size_t>(count));
        handles.resize(1 + static_cast<std::size_t>(std::max(GetKeyboardLayoutList(count, handles.data() + 1), 0)));
    }
    std::vector<const Layout*> layouts;
    std::vector<const Method*> methods;
    const auto add = [](auto& list, const auto* item) {
        if (std::ranges::none_of(list, [item](const auto* other) { return Entry(*other) == Entry(*item); })) list.push_back(item);
    };
    for (const HKL handle : handles) {
        const std::uint32_t number = handle ? Number(handle) : 0;
        if (const auto method = std::ranges::find(kMethods, number, &Method::windows); method != std::end(kMethods)) add(methods, &*method);
        else if (const auto layout = std::ranges::find(kLayouts, number, &Layout::windows); layout != std::end(kLayouts)) add(layouts, &*layout);
    }
    if (std::ranges::none_of(layouts, &Layout::latin)) layouts.push_back(&kFirst);
    if (methods.empty() && layouts.size() == 1 && layouts[0] == &kFirst) return {};
    InputSources sources{"<array>", "<array>" + Entry(*layouts[0]) + "</array>"};
    for (const Layout* layout : layouts) sources.enabled += Entry(*layout);
    for (const Method* method : methods) sources.enabled += Entry(*method);
    sources.enabled += "</array>";
    return sources;
}

}  // namespace WM::Setup
