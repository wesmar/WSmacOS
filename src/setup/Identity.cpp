// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "setup/Identity.h"
#include "support/Handle.h"
#include "support/Json.h"
#include <bcrypt.h>
#include <objbase.h>
#include <algorithm>
#include <array>
#include <format>
#include <fstream>
#include <iterator>

#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "ole32.lib")

namespace WM::Setup {
namespace {

constexpr std::wstring_view kSigns = L"0123456789CDFGHJKLMNPQRTVWXY";  // of Apple's serial numbers

Result<Identity> Make() {
    std::array<unsigned char, 9 + 14 + 3> chance{};
    GUID uuid{};
    if (!BCRYPT_SUCCESS(BCryptGenRandom(nullptr, chance.data(), static_cast<ULONG>(chance.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG)) ||
        FAILED(CoCreateGuid(&uuid)))
        return Fail(ErrorText(L"BCryptGenRandom", ERROR_GEN_FAILURE));
    // No factory of Apple begins its numbers with these letters.
    Identity made{.serial = L"WSM", .board = L"WSM", .uuid = {}, .mac = {}};
    auto at = chance.begin();
    for (int i = 0; i < 9; ++i) made.serial += kSigns[*at++ % kSigns.size()];
    for (int i = 0; i < 14; ++i) made.board += kSigns[*at++ % kSigns.size()];
    made.mac = std::format(L"00-15-5D-{:02X}-{:02X}-{:02X}", at[0], at[1], at[2]);  // the range of Hyper-V
    wchar_t text[40]{};
    StringFromGUID2(uuid, text, static_cast<int>(std::size(text)));
    made.uuid.assign(text + 1, 36);  // without the braces
    return made;
}

}  // namespace

Result<Identity> Identity::Of(const std::filesystem::path& file) {
    if (std::ifstream in(file, std::ios::binary); in) {
        const auto read = Json::Parse(std::string{std::istreambuf_iterator<char>(in), {}});
        if (!read) return Fail(file.wstring() + L": " + read.error());
        Identity identity;
        for (const auto& [key, value] :
             {std::pair{L"serial", &identity.serial}, {L"board", &identity.board}, {L"uuid", &identity.uuid}, {L"mac", &identity.mac}}) {
            auto text = read->RequireString(key);
            if (!text) return Fail(file.wstring() + L": " + text.error());
            *value = std::move(*text);
        }
        return identity;
    }
    auto made = Make();
    if (!made) return made;
    if (auto saved = made->Save(file); !saved) return Fail(saved.error());
    return made;
}

Result<> Identity::Save(const std::filesystem::path& file) const {
    const std::filesystem::path fresh = file.wstring() + L".new";  // half a file would be no Mac at all
    {
        std::ofstream out(fresh, std::ios::binary);
        out << Json::Write(Json::Object{{L"serial", serial}, {L"board", board}, {L"uuid", uuid}, {L"mac", mac}});
        if (!out.flush()) return Fail(ErrorText(fresh.wstring(), GetLastError()));
    }
    if (!MoveFileExW(fresh.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return Fail(ErrorText(file.wstring(), GetLastError()));
    return {};
}

bool Identity::Put(std::wstring_view name, std::wstring value) {
    CharUpperBuffW(value.data(), static_cast<DWORD>(value.size()));
    // Apple's numbers have neither the letter I nor O: whoever typed one has misread a 1 or a 0.
    const auto number = [&] {
        return std::ranges::all_of(value, [](wchar_t c) { return (c >= L'0' && c <= L'9') || (c >= L'A' && c <= L'Z' && c != L'I' && c != L'O'); });
    };
    // Hexadecimal digits, with a dash where `form` has one, and not all of them zero.
    const auto like = [&](std::wstring_view form) {
        return value.find_first_not_of(L"0-") != value.npos &&
               std::ranges::equal(value, form, [](wchar_t c, wchar_t f) { return f == L'-' ? c == f : (c >= L'0' && c <= L'9') || (c >= L'A' && c <= L'F'); });
    };
    if (name == L"serial" && value.size() >= 10 && value.size() <= 12 && number()) {
        serial = std::move(value);
        return true;
    }
    if (name == L"board" && (value.size() == 13 || value.size() == 17) && number()) {
        board = std::move(value);
        return true;
    }
    if (name == L"uuid" && value.starts_with(L'<') && value.ends_with(L'>')) value = value.substr(1, value.size() - 2);
    if (name == L"uuid" && value.size() == 32)
        for (const std::size_t dash : {8, 13, 18, 23}) value.insert(dash, 1, L'-');
    if (name == L"uuid" && like(L"00000000-0000-0000-0000-000000000000")) {
        uuid = std::move(value);
        return true;
    }
    if (name == L"mac") {
        std::ranges::replace(value, L':', L'-');
        // An odd first byte is the address of a group, not of an adapter.
        if (like(L"00-00-00-00-00-00") && !std::wstring_view(L"13579BDF").contains(value[1])) {
            mac = std::move(value);
            return true;
        }
    }
    return false;
}

}  // namespace WM::Setup
