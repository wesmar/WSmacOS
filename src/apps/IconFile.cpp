// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "apps/IconFile.h"
#include "image/Pixels.h"
#include "support/Common.h"
#include <Windows.h>
#include <ShlObj.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#pragma comment(lib, "windowscodecs.lib")

namespace WM::Apps {
namespace {

using Microsoft::WRL::ComPtr;

constexpr UINT kSizes[]{16, 20, 24, 32, 40, 48, 64, 96, 128, 256};  // of small, medium and large icons from 100 to 200 %

#pragma pack(push, 1)
struct Entry {
    std::uint8_t width, height, colors = 0, reserved = 0;
    std::uint16_t planes = 1, bits = 32;
    std::uint32_t size, offset;
};
#pragma pack(pop)

std::string Png(IWICImagingFactory& wic, const Image::Picture& picture, UINT size) {
    const auto scaled = Image::Scaled(wic, picture, size);
    ComPtr<IWICBitmapSource> source, plain;
    ComPtr<IStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
    if (!scaled || FAILED(Image::SourceOf(wic, *scaled, &source)) || FAILED(WICConvertBitmapSource(format, source.Get(), &plain)) ||
        FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream)) || FAILED(wic.CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) ||
        FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) || FAILED(encoder->CreateNewFrame(&frame, nullptr)) ||
        FAILED(frame->Initialize(nullptr)) || FAILED(frame->SetSize(size, size)) || FAILED(frame->SetPixelFormat(&format)) ||
        FAILED(frame->WriteSource(plain.Get(), nullptr)) || FAILED(frame->Commit()) || FAILED(encoder->Commit()))
        return {};
    STATSTG facts{};
    HGLOBAL memory = nullptr;
    if (FAILED(stream->Stat(&facts, STATFLAG_NONAME)) || FAILED(GetHGlobalFromStream(stream.Get(), &memory))) return {};
    const auto* const bytes = static_cast<const char*>(GlobalLock(memory));
    std::string png = bytes ? std::string(bytes, facts.cbSize.LowPart) : std::string();
    GlobalUnlock(memory);
    return png;
}

}  // namespace

bool IsLarge(const std::filesystem::path& png) {
    std::ifstream in(png, std::ios::binary);
    unsigned char head[20]{};  // the last four bytes are the width, the highest one first
    return in.read(reinterpret_cast<char*>(head), sizeof head) && (head[18] << 8 | head[19]) >= static_cast<int>(kIconPixels);
}

bool WriteIcon(const std::filesystem::path& png, const std::filesystem::path& icon) {
    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) return false;
    const std::string bytes = FileBytes(png);
    const auto whole = Image::Decode(*wic.Get(), {reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size()});
    if (!whole) return false;
    const Image::Picture picture = Image::Trimmed(*whole);
    std::vector<Entry> entries;
    std::string pictures;
    for (const UINT size : kSizes) {
        const std::string one = Png(*wic.Get(), picture, size);
        if (one.empty()) return false;
        const auto edge = static_cast<std::uint8_t>(size);  // 0 stands for 256
        entries.push_back(
            {.width = edge,
             .height = edge,
             .size = static_cast<std::uint32_t>(one.size()),
             .offset = static_cast<std::uint32_t>(6 + std::size(kSizes) * sizeof(Entry) + pictures.size())});
        pictures += one;
    }
    const std::uint16_t head[]{0, 1, static_cast<std::uint16_t>(std::size(kSizes))};
    std::error_code ignored;
    const bool before = std::filesystem::exists(icon, ignored);
    std::ofstream out(icon, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(head), sizeof head)
        .write(reinterpret_cast<const char*>(entries.data()), static_cast<std::streamsize>(entries.size() * sizeof(Entry)));
    out.write(pictures.data(), static_cast<std::streamsize>(pictures.size()));
    out.close();
    if (!out) {
        std::filesystem::remove(icon, ignored);
        return false;
    }
    if (before) SHChangeNotify(SHCNE_UPDATEITEM, SHCNF_PATHW, icon.c_str(), nullptr);
    return true;
}

}  // namespace WM::Apps
