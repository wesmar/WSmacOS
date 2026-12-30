// WSmacOS © 2026 Marek Wesołowski - wesmar
// WSmacOSThumb.dll: the pictures that Explorer shows for files of macOS. Windows loads it into a process for itself (dllhost.exe),
// hands it the file as a stream, and keeps the pictures. The program registers it, see apps/FileTypes.cpp.
#include "image/MacIcon.h"
#include <Windows.h>
#include <shlwapi.h>
#include <thumbcache.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <new>

#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "ole32.lib")

using Microsoft::WRL::ComPtr;

namespace {

constexpr CLSID kClsid{0x8e5a4b1c, 0x6d27, 0x4f93, {0xb0, 0xa8, 0x3c, 0x71, 0xd9, 0x5e, 0x2f, 0x46}};  // as in apps/FileTypes.cpp; never change it
constexpr UINT kLeast = 16, kMost = 2560;                                                              // pixels that Explorer asks for

std::atomic<long> g_inUse{0};

class FromStream final : public WM::Image::Readable {
public:
    explicit FromStream(ComPtr<IStream> stream) : m_stream(std::move(stream)) {
        STATSTG about{};
        if (SUCCEEDED(m_stream->Stat(&about, STATFLAG_NONAME))) m_size = about.cbSize.QuadPart;
    }
    [[nodiscard]] std::uint64_t size() const noexcept override { return m_size; }
    [[nodiscard]] bool Read(std::uint64_t at, std::span<std::uint8_t> to) const override {
        if (at > m_size || to.size() > m_size - at || FAILED(m_stream->Seek({.QuadPart = static_cast<LONGLONG>(at)}, STREAM_SEEK_SET, nullptr))) return false;
        while (!to.empty()) {
            ULONG read = 0;
            if (FAILED(m_stream->Read(to.data(), static_cast<ULONG>(std::min<std::size_t>(to.size(), 1u << 30)), &read)) || !read) return false;
            to = to.subspan(read);
        }
        return true;
    }

private:
    ComPtr<IStream> m_stream;
    std::uint64_t m_size = 0;
};

class Provider final : public IInitializeWithStream, public IThumbnailProvider {
public:
    Provider() { ++g_inUse; }
    Provider(const Provider&) = delete;
    Provider& operator=(const Provider&) = delete;

    IFACEMETHODIMP QueryInterface(REFIID wanted, void** object) override {
#pragma warning(suppress : 4838)  // the macro makes a DWORD of a size_t
        static const QITAB kTable[] = {QITABENT(Provider, IInitializeWithStream), QITABENT(Provider, IThumbnailProvider), {}};
        return QISearch(this, kTable, wanted, object);
    }
    IFACEMETHODIMP_(ULONG) AddRef() override { return static_cast<ULONG>(++m_references); }
    IFACEMETHODIMP_(ULONG) Release() override {
        const long left = --m_references;
        if (!left) delete this;
        return static_cast<ULONG>(left);
    }
    IFACEMETHODIMP Initialize(IStream* stream, DWORD) override {
        if (!stream) return E_INVALIDARG;
        if (m_stream) return HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED);
        m_stream = stream;
        return S_OK;
    }
    IFACEMETHODIMP GetThumbnail(UINT size, HBITMAP* bitmap, WTS_ALPHATYPE* alpha) override {
        if (!bitmap || !alpha) return E_POINTER;
        *bitmap = nullptr;
        *alpha = WTSAT_UNKNOWN;
        if (!m_stream) return E_UNEXPECTED;
        ComPtr<IWICImagingFactory> wic;
        if (const HRESULT made = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)); FAILED(made)) return made;
        try {
            const auto picture = WM::Image::PictureOf(std::make_shared<FromStream>(m_stream), std::clamp(size, kLeast, kMost), *wic.Get());
            if (!picture) return E_FAIL;  // Explorer shows the icon of the kind
            const BITMAPINFO info{
                .bmiHeader = {
                    .biSize = sizeof(BITMAPINFOHEADER),
                    .biWidth = static_cast<LONG>(picture->width),
                    .biHeight = -static_cast<LONG>(picture->height),
                    .biPlanes = 1,
                    .biBitCount = 32,
                    .biCompression = BI_RGB}};
            void* pixels = nullptr;
            const HBITMAP made = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
            if (!made || !pixels) return E_OUTOFMEMORY;
            std::memcpy(pixels, picture->pixels.data(), picture->pixels.size() * sizeof picture->pixels[0]);
            *bitmap = made;
            *alpha = WTSAT_ARGB;
            return S_OK;
        } catch (const std::exception&) {  // no memory for what a damaged file says it holds
            return E_FAIL;
        }
    }

private:
    ~Provider() { --g_inUse; }

    std::atomic<long> m_references{1};
    ComPtr<IStream> m_stream;
};

class Factory final : public IClassFactory {
public:
    IFACEMETHODIMP QueryInterface(REFIID wanted, void** object) override {
        if (!object) return E_POINTER;
        *object = wanted == IID_IUnknown || wanted == IID_IClassFactory ? static_cast<IClassFactory*>(this) : nullptr;
        return *object ? S_OK : E_NOINTERFACE;
    }
    IFACEMETHODIMP_(ULONG) AddRef() override { return 2; }  // there is one, as long as the library is loaded
    IFACEMETHODIMP_(ULONG) Release() override { return 1; }
    IFACEMETHODIMP CreateInstance(IUnknown* outer, REFIID wanted, void** object) override {
        if (!object) return E_POINTER;
        *object = nullptr;
        if (outer) return CLASS_E_NOAGGREGATION;
        ComPtr<IInitializeWithStream> provider;
        provider.Attach(new (std::nothrow) Provider());
        return provider ? provider->QueryInterface(wanted, object) : E_OUTOFMEMORY;
    }
    IFACEMETHODIMP LockServer(BOOL lock) override {
        g_inUse += lock ? 1 : -1;
        return S_OK;
    }
};

Factory g_factory;

}  // namespace

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, void*) {
    if (reason == DLL_PROCESS_ATTACH) DisableThreadLibraryCalls(module);
    return TRUE;
}

_Check_return_ STDAPI DllGetClassObject(_In_ REFCLSID wanted, _In_ REFIID what, _Outptr_ LPVOID FAR* object) {
    if (!object) return E_POINTER;
    *object = nullptr;
    return wanted == kClsid ? g_factory.QueryInterface(what, object) : CLASS_E_CLASSNOTAVAILABLE;
}

__control_entrypoint(DllExport) STDAPI DllCanUnloadNow() { return g_inUse == 0 ? S_OK : S_FALSE; }
