// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "image/InstallerPackage.h"
#include "image/Xz.h"
#include "support/Text.h"
extern "C" {
#include <puff.h>
}
#include <shlwapi.h>
#include <wrl/client.h>
#include <xmllite.h>
#include <algorithm>
#include <charconv>
#include <cstring>
#include <format>
#include <optional>
#include <string>

#pragma comment(lib, "xmllite.lib")
#pragma comment(lib, "shlwapi.lib")

namespace WM::Image {
namespace {

using Microsoft::WRL::ComPtr;
using Bytes = std::vector<std::uint8_t>;

constexpr std::size_t kPayloadLimit = std::size_t{1} << 30;  // today 55 MB unpacked

template <class T>
T Big(const std::uint8_t* data) {
    T value = 0;
    for (std::size_t i = 0; i < sizeof(T); ++i) value = static_cast<T>(static_cast<std::uint64_t>(value) << 8 | data[i]);
    return value;
}

std::optional<std::uint64_t> Octal(std::string_view digits) {
    std::uint64_t value = 0;
    const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), value, 8);
    return error == std::errc{} && end == digits.data() + digits.size() ? std::optional(value) : std::nullopt;
}

// The files of a xar table of contents that have data: name, offset in the heap, length.
struct Entry {
    std::wstring name;
    ByteRange range;
};
std::vector<Entry> Entries(const Bytes& xml) {
    std::vector<Entry> list;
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
            if (leaf == L"offset" && parent == L"data") list.back().range.offset = std::wcstoull(text, nullptr, 10);
            if (leaf == L"length" && parent == L"data") list.back().range.length = std::wcstoull(text, nullptr, 10);
        }
    }
    return list;
}

void Header(Bytes& tar, std::string_view name, unsigned mode, std::uint64_t size, std::uint64_t time, char type, std::string_view link) {
    const std::size_t at = tar.size();
    tar.resize(at + 512);
    char* const h = reinterpret_cast<char*>(tar.data()) + at;
    const auto text = [&](std::size_t offset, std::size_t room, std::string_view value) { std::memcpy(h + offset, value.data(), std::min(room, value.size())); };
    text(0, 100, name);
    text(100, 8, std::format("{:07o}", mode));
    text(108, 8, "0000000");
    text(116, 8, "0000000");
    text(124, 12, std::format("{:011o}", size));
    text(136, 12, std::format("{:011o}", time));
    std::memset(h + 148, ' ', 8);  // the checksum counts itself as spaces
    h[156] = type;
    text(157, 100, link);
    text(257, 8, std::string_view("ustar\0" "00", 8));
    unsigned sum = 0;
    for (std::size_t i = 0; i < 512; ++i) sum += static_cast<unsigned char>(h[i]);
    text(148, 8, std::format("{:06o}", sum) + '\0');
}

void Data(Bytes& tar, std::span<const std::uint8_t> data) {
    tar.insert(tar.end(), data.begin(), data.end());
    tar.resize((tar.size() + 511) / 512 * 512);
}

// A name or link longer than the header's 100 bytes goes into a pax record before it.
void Member(Bytes& tar, std::string_view name, unsigned mode, std::uint64_t time, char type, std::string_view link, std::span<const std::uint8_t> data) {
    std::string records;
    for (const auto& [key, value] : {std::pair<std::string_view, std::string_view>{"path", name}, {"linkpath", link}}) {
        if (value.size() <= 100) continue;
        const std::size_t rest = key.size() + value.size() + 3;  // blank, '=', line end
        std::size_t length = rest + 1;
        while (std::to_string(length).size() + rest != length) length = std::to_string(length).size() + rest;  // it counts its own digits
        records += std::format("{} {}={}\n", length, key, value);
    }
    if (!records.empty()) {
        Header(tar, "pax", 0644, records.size(), time, 'x', {});
        Data(tar, {reinterpret_cast<const std::uint8_t*>(records.data()), records.size()});
    }
    Header(tar, name, mode, data.size(), time, type, link);
    Data(tar, data);
}

std::unexpected<std::wstring> Broken() { return Fail(Text::Get(IDS_ERR_PACKAGE)); }

}  // namespace

Result<InstallerPackage> InstallerPackage::Open(const std::filesystem::path& file) {
    InstallerPackage package;
    package.m_file.reset(CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!package.m_file) return Fail(ErrorText(file.wstring(), GetLastError()));
    const auto header = package.Read({0, 28});
    if (!header) return Fail(header.error());
    const std::uint8_t* h = header->data();
    if (Big<std::uint32_t>(h) != 0x78617221) return Broken();  // "xar!"
    const std::uint64_t size = Big<std::uint16_t>(h + 4), packed = Big<std::uint64_t>(h + 8), unpacked = Big<std::uint64_t>(h + 16);
    if (packed < 6 || packed > 1u << 24 || unpacked > 1u << 26) return Broken();
    const auto table = package.Read({size, packed});
    if (!table) return Fail(table.error());
    Bytes xml(static_cast<std::size_t>(unpacked));
    unsigned long length = static_cast<unsigned long>(unpacked), source = static_cast<unsigned long>(packed - 2);
    if (puff(xml.data(), &length, table->data() + 2, &source) != 0 || length != unpacked) return Broken();  // behind the zlib header
    bool image = false;
    for (const Entry& entry : Entries(xml)) {
        const ByteRange range{entry.range.offset + size + packed, entry.range.length};
        if (entry.name == L"Payload") package.m_payload = range;
        if (entry.name == L"SharedSupport.dmg") image = true;
    }
    if (!package.m_payload.length || !image) return Broken();
    LARGE_INTEGER bytes{};
    if (!GetFileSizeEx(package.m_file.get(), &bytes)) return Fail(ErrorText(file.wstring(), GetLastError()));
    package.m_size = static_cast<std::uint64_t>(bytes.QuadPart);
    return package;
}

Result<Bytes> InstallerPackage::Read(ByteRange range) const {
    Bytes data(static_cast<std::size_t>(range.length));
    LARGE_INTEGER at;
    at.QuadPart = static_cast<LONGLONG>(range.offset);
    DWORD read = 0;
    if (!SetFilePointerEx(m_file.get(), at, nullptr, FILE_BEGIN) || !ReadFile(m_file.get(), data.data(), static_cast<DWORD>(data.size()), &read, nullptr))
        return Fail(ErrorText(Text::Get(IDS_ERR_PACKAGE), GetLastError()));
    if (read != data.size()) return Broken();
    return data;
}

Result<Bytes> InstallerPackage::ApplicationTar(const ProgressFn& progress) const {
    if (m_payload.length > kPayloadLimit) return Broken();
    const auto payload = Read(m_payload);
    if (!payload) return Fail(payload.error());
    const std::span<const std::uint8_t> in(*payload);
    if (in.size() < 12 || std::memcmp(in.data(), "pbzx", 4) != 0) return Broken();
    Bytes cpio;
    for (std::size_t at = 12; at + 16 <= in.size();) {
        const std::uint64_t unpacked = Big<std::uint64_t>(&in[at]), packed = Big<std::uint64_t>(&in[at + 8]);
        at += 16;
        if (packed > in.size() - at || unpacked > kPayloadLimit - cpio.size()) return Broken();
        const auto block = in.subspan(at, static_cast<std::size_t>(packed));
        if (block.size() >= 6 && std::memcmp(block.data(), "\xFD" "7zXZ", 6) == 0) {
            if (auto done = DecompressXz(block, cpio, static_cast<std::size_t>(unpacked)); !done) return Fail(done.error());
        } else {
            cpio.insert(cpio.end(), block.begin(), block.end());
        }
        at += block.size();
        if (progress) progress(at, in.size());
    }

    // cpio "odc": 76 octal digits, then the name and the data, nothing aligned.
    Bytes tar;
    tar.reserve(cpio.size() + cpio.size() / 16);
    const std::string_view all(reinterpret_cast<const char*>(cpio.data()), cpio.size());
    for (std::size_t at = 0;;) {
        if (all.size() - at < 76 || all.substr(at, 6) != "070707") return Broken();
        const auto mode = Octal(all.substr(at + 18, 6)), time = Octal(all.substr(at + 48, 11)), nameSize = Octal(all.substr(at + 59, 6)),
                   dataSize = Octal(all.substr(at + 65, 11));
        at += 76;
        if (!mode || !time || !nameSize || !dataSize || !*nameSize || *nameSize > all.size() - at || *dataSize > all.size() - at - *nameSize) return Broken();
        std::string_view name = all.substr(at, static_cast<std::size_t>(*nameSize) - 1);
        at += static_cast<std::size_t>(*nameSize);
        const std::string_view data = all.substr(at, static_cast<std::size_t>(*dataSize));
        at += data.size();
        if (name == "TRAILER!!!") break;
        for (const std::string_view prefix : {"./", "Applications/"})
            if (name.starts_with(prefix)) name.remove_prefix(prefix.size());
        if (name.empty() || name == "." || name == "Applications") continue;
        if (name.starts_with('/') || name.contains("..")) return Broken();
        const unsigned bits = static_cast<unsigned>(*mode) & 07777, kind = static_cast<unsigned>(*mode) & 0170000;
        const std::span bytes(reinterpret_cast<const std::uint8_t*>(data.data()), data.size());
        if (kind == 0040000) Member(tar, name, bits, *time, '5', {}, {});
        else if (kind == 0120000) Member(tar, name, bits, *time, '2', data, {});
        else Member(tar, name, bits, *time, '0', {}, bytes);
    }
    return tar;
}

void AddTarFile(Bytes& tar, std::string_view name, unsigned mode, std::span<const std::uint8_t> data) { Member(tar, name, mode, 0, '0', {}, data); }

void FinishTar(Bytes& tar) { tar.resize(tar.size() + 1024); }

}  // namespace WM::Image
