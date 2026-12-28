// WSmacOS © 2026 Marek Wesołowski - wesmar
// The library of the pictures shows no text, and has none: what it takes from the program asks for a message only on its way to
// an error that nobody reads here.
#include "support/Text.h"

namespace WM::Text {

std::wstring Get(UINT) { return {}; }
std::wstring Current() { return L"en"; }
LANGID SystemLanguage() { return MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US); }

namespace detail {
std::wstring VFormat(UINT, std::wformat_args) { return {}; }
}  // namespace detail

}  // namespace WM::Text
