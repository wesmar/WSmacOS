// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "apps/Shortcut.h"
#include <ShlObj.h>
#include <wrl/client.h>
#include <algorithm>
#include <fstream>
#include <functional>
#include <iterator>
#include <vector>

namespace WM::Apps {
namespace {

namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;

constexpr std::wstring_view kOpen = L"open-app --start ";

// An icon file may hold a PNG picture as it is.
bool WriteIcon(const fs::path& png, const fs::path& icon) {
    std::ifstream in(png, std::ios::binary);
    const std::string picture{std::istreambuf_iterator<char>(in), {}};
    constexpr std::size_t kSize = 16;  // of the picture: its width and height, of which the lowest bytes will do
    if (picture.size() < kSize + 8) return false;
    const char width = picture[kSize + 3], height = picture[kSize + 7];
    const auto length = static_cast<std::uint32_t>(picture.size());
    const char head[22]{0, 0, 1, 0, 1, 0, width, height, 0, 0, 1, 0, 32, 0, static_cast<char>(length), static_cast<char>(length >> 8), static_cast<char>(length >> 16), static_cast<char>(length >> 24), 22};
    std::ofstream out(icon, std::ios::binary | std::ios::trunc);
    out.write(head, sizeof head).write(picture.data(), static_cast<std::streamsize>(picture.size()));
    return static_cast<bool>(out.flush());
}

// The name as a file of Windows may have it.
std::wstring FileName(std::wstring name) {
    std::ranges::replace_if(name, [](wchar_t c) { return c < L' ' || std::wstring_view(L"\\/:*?\"<>|").contains(c); }, L'-');
    return name;
}

// Those of ours on the desktop.
void OnEach(const std::function<void(const fs::path& file, IShellLinkW& link, IPersistFile& saved)>& visit) {
    std::error_code ignored;
    std::vector<fs::path> files;
    for (const auto& item : fs::directory_iterator(KnownFolder(FOLDERID_Desktop), ignored))
        if (_wcsicmp(item.path().extension().c_str(), L".lnk") == 0) files.push_back(item.path());
    for (const fs::path& file : files) {
        ComPtr<IShellLinkW> link;
        ComPtr<IPersistFile> saved;
        wchar_t program[1024]{}, arguments[INFOTIPSIZE]{};
        if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) || FAILED(link.As(&saved)) || FAILED(saved->Load(file.c_str(), STGM_READWRITE)) ||
            link->GetPath(program, static_cast<int>(std::size(program)), nullptr, 0) != S_OK || FAILED(link->GetArguments(arguments, static_cast<int>(std::size(arguments)))))
            continue;
        if (_wcsicmp(program, ModulePath().c_str()) == 0 && std::wstring_view(arguments).starts_with(kOpen)) visit(file, *link.Get(), *saved.Get());
    }
}

}  // namespace

Result<> MakeShortcut(const App& app) {
    const fs::path file = KnownFolder(FOLDERID_Desktop) / (FileName(app.name) + L".lnk"), icon = fs::path(app.icon).replace_extension(L"ico");
    const std::wstring program = ModulePath(), arguments = std::wstring(kOpen) + app.id;
    ComPtr<IShellLinkW> link;
    ComPtr<IPersistFile> saved;
    HRESULT result = CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link));
    if (SUCCEEDED(result)) result = link->SetPath(program.c_str());
    if (SUCCEEDED(result)) result = link->SetArguments(arguments.c_str());
    if (SUCCEEDED(result)) result = link->SetShowCmd(SW_SHOWMINNOACTIVE);  // a Windows older than 11 24H2 opens a console for it
    if (SUCCEEDED(result) && WriteIcon(app.icon, icon)) result = link->SetIconLocation(icon.c_str(), 0);
    if (SUCCEEDED(result)) result = link.As(&saved);
    if (SUCCEEDED(result)) result = saved->Save(file.c_str(), TRUE);
    return SUCCEEDED(result) ? Result<>{} : Fail(ErrorText(file.wstring(), static_cast<unsigned long>(result)));
}

void RemoveShortcuts() {
    OnEach([](const fs::path& file, IShellLinkW&, IPersistFile&) {
        std::error_code ignored;
        fs::remove(file, ignored);
    });
}

void RepointShortcuts(const fs::path& from, const fs::path& to) {
    OnEach([&](const fs::path& file, IShellLinkW& link, IPersistFile& saved) {
        wchar_t icon[1024]{};
        int index = 0;
        if (FAILED(link.GetIconLocation(icon, static_cast<int>(std::size(icon)), &index)) || !icon[0]) return;
        const fs::path inside = fs::path(icon).lexically_relative(from);
        if (inside.empty() || *inside.begin() == L"..") return;
        if (SUCCEEDED(link.SetIconLocation((to / inside).c_str(), index))) saved.Save(file.c_str(), TRUE);
    });
}

}  // namespace WM::Apps
