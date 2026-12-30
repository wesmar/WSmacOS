// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "gpu/Cards.h"
#include "gpu/Library.h"
#include "support/Handle.h"
#include "support/Child.h"
#include "support/Text.h"
#include <dxgi.h>
#include <wrl/client.h>
#include <algorithm>
#include <format>
#include <ranges>
#include <thread>

namespace WM::Gpu {
namespace {

constexpr DWORD kPatienceMs = 20'000;  // for drivers; they need about 0.2 s

// "<*, + or ->\t<id>\t<name>\t<Vulkan>\t<gpu or cpu>[\t<what it lacks>]..."
std::optional<Card> Parse(std::string_view line) {
    std::vector<std::wstring> fields;
    for (const auto field : std::views::split(line, '\t')) fields.push_back(FromUtf8(std::string_view(field)));
    if (fields.size() < 5) return std::nullopt;
    return Card{
        .id = std::move(fields[1]),
        .name = std::move(fields[2]),
        .vulkan = std::move(fields[3]),
        .lacks = {std::make_move_iterator(fields.begin() + 5), std::make_move_iterator(fields.end())},
        .chosen = fields[0] == L"*",
        .processor = fields[4] == L"cpu"};
}

}  // namespace

Result<std::vector<Card>> Cards() {
    const auto child = StartSelf({L"cards"});
    if (!child) return Fail(child.error());
    // The pipe ends with the process, whatever became of it.
    const std::jthread watch([process = child->process.get()] {
        if (WaitForSingleObject(process, kPatienceMs) == WAIT_TIMEOUT) TerminateProcess(process, ERROR_TIMEOUT);
    });
    const std::string text = ReadToEnd(*child);
    WaitForSingleObject(child->process.get(), INFINITE);
    DWORD code = 0;
    if (!GetExitCodeProcess(child->process.get(), &code) || code) {
        // Its own message, when it is not the driver that fails but our library.
        if (code == 1 && !text.empty()) return Fail(FromUtf8(std::string_view(text).substr(0, text.find_first_of("\r\n"))));
        return Fail(Text::Get(IDS_CHECK_DRIVER_FAILS));
    }

    std::vector<Card> cards;
    for (const auto part : std::views::split(text, '\n')) {
        std::string_view line(part);
        if (line.ends_with('\r')) line.remove_suffix(1);
        if (auto card = Parse(line)) cards.push_back(std::move(*card));
    }
    return cards;
}

Result<std::string> DescribeCards(const std::wstring& path) {
    const auto library = Library::Load(path);
    if (!library) return Fail(library.error());
    std::string text(std::size_t{1} << 16, '\0');
    text.resize(std::min(text.size(), library->cards(text.data(), text.size())));
    return text;
}

void Choose(const std::wstring& id) {
    // The name is Mesa's, the library reads it on every system.
    if (!id.empty()) SetEnvironmentVariableW(L"MESA_VK_DEVICE_SELECT", id.c_str());
}

std::uint64_t OwnMemoryMb(const std::wstring& id) {
    Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return 0;
    std::uint64_t most = 0;
    Microsoft::WRL::ComPtr<IDXGIAdapter1> card;
    for (UINT i = 0; SUCCEEDED(factory->EnumAdapters1(i, card.ReleaseAndGetAddressOf())); ++i) {
        DXGI_ADAPTER_DESC1 facts{};
        if (FAILED(card->GetDesc1(&facts)) || facts.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;
        if (id.empty() || id == std::format(L"{:04x}:{:04x}", facts.VendorId, facts.DeviceId))
            most = std::max<std::uint64_t>(most, facts.DedicatedVideoMemory >> 20);
    }
    return most;
}

}  // namespace WM::Gpu
