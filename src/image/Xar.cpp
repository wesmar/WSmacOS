// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "image/Xar.h"
#include "image/Inflate.h"
#include <Windows.h>
#include <shlwapi.h>
#include <wrl/client.h>
#include <xmllite.h>
#include <bit>
#include <cstring>

#pragma comment(lib, "xmllite.lib")
#pragma comment(lib, "shlwapi.lib")

namespace WM::Image {
namespace {

using Microsoft::WRL::ComPtr;

constexpr std::size_t kHead = 28;
constexpr std::uint64_t kMostPacked = 1u << 24, kMostTable = 1u << 26;

template <class T>
T Big(const std::uint8_t* from) {
    T value;
    std::memcpy(&value, from, sizeof value);
    return std::byteswap(value);
}

std::vector<XarEntry> Entries(const std::vector<std::uint8_t>& xml) {
    std::vector<XarEntry> list;
    ComPtr<IStream> stream;
    stream.Attach(SHCreateMemStream(xml.data(), static_cast<UINT>(xml.size())));
    ComPtr<IXmlReader> reader;
    if (!stream || FAILED(CreateXmlReader(IID_PPV_ARGS(reader.GetAddressOf()), nullptr)) ||
        FAILED(reader->SetProperty(XmlReaderProperty_DtdProcessing, DtdProcessing_Prohibit)) || FAILED(reader->SetInput(stream.Get())))
        return list;
    std::vector<std::wstring> path;
    XmlNodeType type{};
    while (reader->Read(&type) == S_OK) {
        const wchar_t* text = nullptr;
        if (type == XmlNodeType_Element) {
            reader->GetLocalName(&text, nullptr);
            path.emplace_back(text);
            if (path.back() == L"file") list.emplace_back();
            if (reader->IsEmptyElement()) path.pop_back();
        } else if (type == XmlNodeType_EndElement && !path.empty()) {
            path.pop_back();
        } else if (type == XmlNodeType_Text && path.size() >= 2 && !list.empty()) {
            reader->GetValue(&text, nullptr);
            const std::wstring &leaf = path.back(), &parent = path[path.size() - 2];
            if (leaf == L"name" && parent == L"file") list.back().name = text;
            if (leaf == L"offset" && parent == L"data") list.back().offset = std::wcstoull(text, nullptr, 10);
            if (leaf == L"length" && parent == L"data") list.back().length = std::wcstoull(text, nullptr, 10);
        }
    }
    return list;
}

}  // namespace

std::optional<std::vector<XarEntry>> ReadXar(const Readable& file) {
    std::uint8_t head[kHead];
    if (file.size() < kHead || !file.Read(0, head) || std::memcmp(head, "xar!", 4) != 0) return std::nullopt;
    const std::uint64_t size = Big<std::uint16_t>(head + 4), packed = Big<std::uint64_t>(head + 8), unpacked = Big<std::uint64_t>(head + 16);
    if (packed < 6 || packed > kMostPacked || unpacked > kMostTable) return std::nullopt;
    std::vector<std::uint8_t> table(static_cast<std::size_t>(packed)), xml;
    if (!file.Read(size, table)) return std::nullopt;
    const bool whole = Inflate(std::span(table).subspan(2), [&](std::span<const std::uint8_t> data) {  // behind the zlib header
        xml.insert(xml.end(), data.begin(), data.end());
        return xml.size() <= unpacked;
    });
    if (!whole || xml.size() != unpacked) return std::nullopt;
    std::vector<XarEntry> entries = Entries(xml);
    std::erase_if(entries, [](const XarEntry& entry) { return !entry.length; });
    for (XarEntry& entry : entries) entry.offset += size + packed;
    return entries;
}

}  // namespace WM::Image
