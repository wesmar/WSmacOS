// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "windows/DragOut.h"
#include <ShlObj.h>
#include <commoncontrols.h>
#include <shellapi.h>
#include <wrl/client.h>
#include <wrl/implements.h>
#include <algorithm>
#include <format>
#include <span>

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shell32.lib")

namespace WM::Windows {
namespace {

using Microsoft::WRL::ComPtr;

constexpr std::uint16_t kEscape = 0x29;
constexpr std::size_t kMostFiles = 5000;

std::wstring NameOf(std::wstring_view file) { return std::wstring(file.substr(file.find_last_of(L"/\\") + 1)); }

HRESULT Set(IDataObject& data, UINT format, std::span<const std::byte> bytes) {
    const HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes.size());
    if (!memory) return E_OUTOFMEMORY;
    if (void* const at = GlobalLock(memory)) {
        std::memcpy(at, bytes.data(), bytes.size());
        GlobalUnlock(memory);
    }
    FORMATETC kind{static_cast<CLIPFORMAT>(format), nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    STGMEDIUM medium{.tymed = TYMED_HGLOBAL, .hGlobal = memory, .pUnkForRelease = nullptr};
    const HRESULT hr = data.SetData(&kind, &medium, TRUE);  // takes the memory, and the place of what was there before
    if (FAILED(hr)) GlobalFree(memory);
    return hr;
}

// The icon that Windows has for such a file, under the mouse.
void Dress(IDataObject& data, const std::wstring& name, bool folder) {
    SHFILEINFOW about{};
    ComPtr<IImageList> icons;
    HICON icon = nullptr;
    if (!SHGetFileInfoW(
            name.c_str(), folder ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL, &about, sizeof about, SHGFI_USEFILEATTRIBUTES | SHGFI_SYSICONINDEX) ||
        FAILED(SHGetImageList(SHIL_EXTRALARGE, IID_PPV_ARGS(&icons))) || FAILED(icons->GetIcon(about.iIcon, ILD_TRANSPARENT, &icon)))
        return;
    const IconHandle owned(icon);
    int width = 0, height = 0;
    if (FAILED(icons->GetIconSize(&width, &height))) return;
    const BITMAPINFO kind{
        .bmiHeader = {.biSize = sizeof(BITMAPINFOHEADER), .biWidth = width, .biHeight = height, .biPlanes = 1, .biBitCount = 32, .biCompression = BI_RGB}};
    void* bits = nullptr;
    Gdi<HBITMAP> bitmap(CreateDIBSection(nullptr, &kind, DIB_RGB_COLORS, &bits, nullptr, 0));
    const MemoryDc canvas(CreateCompatibleDC(nullptr));
    if (!bitmap || !canvas) return;
    const HGDIOBJ before = SelectObject(canvas.get(), bitmap.get());
    DrawIconEx(canvas.get(), 0, 0, icon, width, height, 0, nullptr, DI_NORMAL);
    SelectObject(canvas.get(), before);
    ComPtr<IDragSourceHelper> helper;
    if (FAILED(CoCreateInstance(CLSID_DragDropHelper, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&helper)))) return;
    SHDRAGIMAGE image{.sizeDragImage = {width, height}, .ptOffset = {width / 2, height / 2}, .hbmpDragImage = bitmap.get(), .crColorKey = CLR_NONE};
    if (SUCCEEDED(helper->InitializeFromBitmap(&image, &data))) (void)bitmap.release();  // it is the helper's now
}

}  // namespace

class DragOut::Source : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>, IDropSource> {
public:
    Source(DragOut& drag, IDataObject& data, const std::function<bool(HWND)>& home) : m_drag(drag), m_data(data), m_home(home) {}
    [[nodiscard]] End end() const noexcept { return m_end; }

    STDMETHODIMP QueryContinueDrag(BOOL escape, DWORD keys) override {
        if (escape) return DRAGDROP_S_CANCEL;
        POINT at;
        if (GetCursorPos(&at) && m_home(WindowFromPoint(at))) {
            m_end = keys & MK_LBUTTON ? End::Back : End::BackLetGo;
            return DRAGDROP_S_CANCEL;
        }
        if (keys & MK_LBUTTON) return S_OK;
        return m_effect != DROPEFFECT_NONE && m_drag.Bring(m_data) ? DRAGDROP_S_DROP : DRAGDROP_S_CANCEL;
    }
    STDMETHODIMP GiveFeedback(DWORD effect) override { m_effect = effect; return DRAGDROP_S_USEDEFAULTCURSORS; }

private:
    DragOut& m_drag;
    IDataObject& m_data;
    const std::function<bool(HWND)>& m_home;
    DWORD m_effect = DROPEFFECT_NONE;  // what the program under the mouse would do
    End m_end = End::Over;
};

DragOut::DragOut(Bridges::MacFiles files, std::function<void(std::uint16_t, bool)> key, LogFn log)
    : m_key(std::move(key)),
      m_log(std::move(log)),
      m_found(CreateEventW(nullptr, TRUE, FALSE, nullptr)),
      m_end(CreateEventW(nullptr, TRUE, FALSE, nullptr)),
      m_macFiles(std::move(files)) {}

DragOut::~DragOut() {
    SetEvent(m_end.get());
    if (m_finder.joinable()) m_finder.join();
    m_macFiles.Remove();
}

void DragOut::Has(std::vector<std::wstring> files) {
    if (m_under || files.empty()) return;
    if (files.size() > kMostFiles) files.resize(kMostFiles);
    if (m_finder.joinable()) m_finder.join();
    {
        const std::scoped_lock guard(m_lock);
        m_files = files;
        m_places.clear();
    }
    ResetEvent(m_found.get());
    m_macFiles.Take(std::move(files));
    m_finder = std::jthread([this] {  // the drive answers for each file by itself
        std::vector<std::wstring> places = m_macFiles.InPlace();
        {
            const std::scoped_lock guard(m_lock);
            m_places = std::move(places);
        }
        SetEvent(m_found.get());
    });
    m_has = true;
}

DragOut::End DragOut::Go(const std::function<bool(HWND)>& home) {
    if (!m_has || m_under.exchange(true)) return End::Back;
    const ScopeExit done([this] { m_under = false; });
    const bool begun = SUCCEEDED(OleInitialize(nullptr));
    const ScopeExit leave([begun] { if (begun) OleUninitialize(); });
    std::vector<std::wstring> names;
    {
        const std::scoped_lock guard(m_lock);
        names = m_places.empty() ? m_files : m_places;
    }
    End end = End::Over;
    DWORD effect = DROPEFFECT_NONE;
    if (ComPtr<IDataObject> data; SUCCEEDED(SHCreateDataObject(nullptr, 0, nullptr, nullptr, IID_PPV_ARGS(&data)))) {
        const DWORD attributes = names.front().starts_with(L'/') ? INVALID_FILE_ATTRIBUTES : GetFileAttributesW(names.front().c_str());
        Dress(*data.Get(), NameOf(names.front()), attributes != INVALID_FILE_ATTRIBUTES && attributes & FILE_ATTRIBUTE_DIRECTORY);
        // What the programs under the way get to see. Files that are not on the drive have no place yet, only their names.
        if (names.front().starts_with(L'/')) names = m_macFiles.Awaited();
        const auto source = Microsoft::WRL::Make<Source>(*this, *data.Get(), home);
        if (source && SUCCEEDED(Set(*data.Get(), CF_HDROP, Bridges::DropList(names)))) {
            (void)DoDragDrop(data.Get(), source.Get(), DROPEFFECT_COPY, &effect);
            end = source->end();
        }
    }
    if (end == End::BackLetGo) m_has = false;
    if (end != End::Over) return end;
    GiveUp();
    if (m_log) m_log(std::format(L"windows: {} files of macOS {}", names.size(), effect == DROPEFFECT_NONE ? L"not taken by Windows" : L"taken by Windows"));
    return end;
}

void DragOut::GiveUp() {
    m_has = false;
    for (const bool down : {true, false}) m_key(kEscape, down);
}

bool DragOut::Bring(IDataObject& data) {
    const HCURSOR before = SetCursor(LoadCursorW(nullptr, IDC_APPSTARTING));
    const ScopeExit shown([before] { SetCursor(before); });
    // The windows of this thread live on meanwhile. Escape: the person has changed their mind.
    const auto wait = [this](HANDLE event) {
        const HANDLE events[]{event, m_end.get()};
        for (;;) {
            const DWORD what = MsgWaitForMultipleObjects(2, events, FALSE, INFINITE, QS_ALLINPUT) - WAIT_OBJECT_0;
            if (what != 2) return what == 0;
            for (MSG message; PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE);) {
                if (message.message == WM_KEYDOWN && message.wParam == VK_ESCAPE) return false;
                if (message.message < WM_KEYFIRST || message.message > WM_KEYLAST) DispatchMessageW(&message);
            }
        }
    };
    if (!wait(m_found.get())) return false;
    std::vector<std::wstring> files;
    {
        const std::scoped_lock guard(m_lock);
        files = m_places;
    }
    if (files.empty()) {
        m_macFiles.Copy(true);
        const auto came = m_macFiles.Wait(wait);
        m_macFiles.Stop();
        if (came == Bridges::MacFiles::Came::Some && m_log) m_log(L"windows: some files of macOS could not be read");
        if (came != Bridges::MacFiles::Came::None) files = m_macFiles.Copies();
    }
    return !files.empty() && SUCCEEDED(Set(data, CF_HDROP, Bridges::DropList(files)));
}

}  // namespace WM::Windows
