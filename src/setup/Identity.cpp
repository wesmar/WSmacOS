// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "setup/Identity.h"
#include "support/Handle.h"
#include "support/Json.h"
#include <bcrypt.h>
#include <objbase.h>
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
    if (!BCRYPT_SUCCESS(BCryptGenRandom(nullptr, chance.data(), static_cast<ULONG>(chance.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG)) || FAILED(CoCreateGuid(&uuid)))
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
        for (const auto& [key, value] : {std::pair{L"serial", &identity.serial}, {L"board", &identity.board}, {L"uuid", &identity.uuid}, {L"mac", &identity.mac}}) {
            auto text = read->RequireString(key);
            if (!text) return Fail(file.wstring() + L": " + text.error());
            *value = std::move(*text);
        }
        return identity;
    }
    auto made = Make();
    if (!made) return made;
    std::ofstream out(file, std::ios::binary);
    out << Json::Write(Json::Object{{L"serial", made->serial}, {L"board", made->board}, {L"uuid", made->uuid}, {L"mac", made->mac}});
    if (!out.flush()) return Fail(ErrorText(file.wstring(), GetLastError()));
    return made;
}

}  // namespace WM::Setup
