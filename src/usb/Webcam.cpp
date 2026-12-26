// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "usb/Webcam.h"
#include "support/Text.h"
#include <Windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/implements.h>
#include <ks.h>
#include <ksmedia.h>
#include <algorithm>
#include <array>
#include <format>
#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mf.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "cfgmgr32.lib")

namespace WM::Usb {
namespace {

using Microsoft::WRL::ComPtr;

constexpr DWORD kStream = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
constexpr std::size_t kMostIntervals = 16, kMostModes = 64;  // the descriptors have to fit

// The camera was pulled out, or has another driver now.
bool Gone(HRESULT hr) {
    return hr == MF_E_VIDEO_RECORDING_DEVICE_INVALIDATED || hr == HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND) || hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) ||
           hr == HRESULT_FROM_WIN32(ERROR_DEVICE_NOT_CONNECTED);
}

// Media Foundation for a thread. The editions N of Windows come without it.
class Media {
public:
    Media() : m_ready(Present() && SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {
        if (m_ready && FAILED(MFStartup(MF_VERSION, MFSTARTUP_LITE))) CoUninitialize(), m_ready = false;
    }
    ~Media() { if (m_ready) MFShutdown(), CoUninitialize(); }
    Media(const Media&) = delete;
    Media& operator=(const Media&) = delete;
    [[nodiscard]] explicit operator bool() const noexcept { return m_ready; }

private:
    static bool Present() {
        return std::ranges::all_of(std::array{L"mfplat.dll", L"mf.dll", L"mfreadwrite.dll"},
                                   [](const wchar_t* name) { return LoadLibraryExW(name, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32) != nullptr; });
    }
    bool m_ready;
};

// Gets the pictures of an open camera, one for each request.
class Catcher final : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>, IMFSourceReaderCallback> {
public:
    explicit Catcher(HANDLE arrived) : m_arrived(arrived) {}
    struct Catch {
        HRESULT result = S_OK;
        ComPtr<IMFSample> sample;
    };
    [[nodiscard]] std::optional<Catch> Take() {
        const std::scoped_lock guard(m_lock);
        return std::exchange(m_catch, std::nullopt);
    }
    // The camera may answer after its owner is gone.
    void Leave() {
        const std::scoped_lock guard(m_lock);
        m_arrived = nullptr;
    }
    IFACEMETHODIMP OnReadSample(HRESULT result, DWORD, DWORD flags, LONGLONG, IMFSample* sample) override {
        const std::scoped_lock guard(m_lock);
        if (SUCCEEDED(result) && flags & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_ENDOFSTREAM)) result = MF_E_END_OF_STREAM;
        m_catch = Catch{result, sample};
        if (m_arrived) SetEvent(m_arrived);
        return S_OK;
    }
    IFACEMETHODIMP OnFlush(DWORD) override { return S_OK; }
    IFACEMETHODIMP OnEvent(DWORD, IMFMediaEvent*) override { return S_OK; }

private:
    std::mutex m_lock;
    HANDLE m_arrived;
    std::optional<Catch> m_catch;
};

const GUID& SubtypeOf(Mode::Format format) {
    return format == Mode::Format::Nv12 ? MFVideoFormat_NV12 : format == Mode::Format::Yuy2 ? MFVideoFormat_YUY2 : MFVideoFormat_MJPG;
}

struct Offer {  // one of the types a camera has by itself
    Mode::Format format;
    UINT32 width, height, interval;
};

std::optional<Offer> OfferOf(IMFMediaType& type) {
    GUID subtype{};
    UINT32 width = 0, height = 0, frames = 0, seconds = 0;
    if (FAILED(type.GetGUID(MF_MT_SUBTYPE, &subtype)) || FAILED(MFGetAttributeSize(&type, MF_MT_FRAME_SIZE, &width, &height)) ||
        FAILED(MFGetAttributeRatio(&type, MF_MT_FRAME_RATE, &frames, &seconds)) || !frames || !seconds || width - 1 >= 0xFFFF || height - 1 >= 0xFFFF)
        return std::nullopt;
    const auto rest = std::pair{std::pair{width, height}, static_cast<UINT32>(10'000'000ull * seconds / frames)};
    for (const Mode::Format format : {Mode::Format::Nv12, Mode::Format::Yuy2, Mode::Format::Mjpeg})
        if (subtype == SubtypeOf(format) && rest.second) return Offer{format, width, height, rest.second};
    return std::nullopt;
}

struct Opened {
    ComPtr<IMFMediaSource> source;
    ComPtr<IMFSourceReader> reader;
};

// The camera with that path; without a `catcher` only to ask what it can do.
HRESULT Open(const std::wstring& path, IMFSourceReaderCallback* catcher, Opened& opened) {
    ComPtr<IMFAttributes> device, how;
    HRESULT hr = MFCreateAttributes(&device, 2);
    if (SUCCEEDED(hr)) hr = device->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    if (SUCCEEDED(hr)) hr = device->SetString(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK, path.c_str());
    if (SUCCEEDED(hr)) hr = MFCreateDeviceSource(device.Get(), &opened.source);
    if (SUCCEEDED(hr)) hr = MFCreateAttributes(&how, 1);
    if (SUCCEEDED(hr) && catcher) hr = how->SetUnknown(MF_SOURCE_READER_ASYNC_CALLBACK, catcher);
    if (SUCCEEDED(hr)) hr = MFCreateSourceReaderFromMediaSource(opened.source.Get(), how.Get(), &opened.reader);
    return hr;
}

class Webcam final : public Lens {
public:
    Webcam(std::wstring path, std::wstring name, std::vector<Mode> modes, LogFn log)
        : m_path(std::move(path)), m_name(std::move(name)), m_modes(std::move(modes)), m_log(std::move(log)), m_worker([this] { Work(); }) {}
    ~Webcam() override {
        Webcam::Close();
        SetEvent(m_end.get());
    }

    [[nodiscard]] const std::wstring& name() const noexcept override { return m_name; }
    [[nodiscard]] const std::vector<Mode>& modes() const noexcept override { return m_modes; }
    void Open(const Mode& mode, UINT32 interval, PictureFn picture) override {
        const std::scoped_lock guard(m_lock);
        m_order = {mode.format, mode.width, mode.height, interval};
        m_picture = std::move(picture);
        SetEvent(m_changed.get());
    }
    void Close() override {
        const std::scoped_lock guard(m_lock);
        m_order.reset();
        m_picture = nullptr;
        SetEvent(m_changed.get());
    }

private:
    void Work() {
        const Media media;
        Opened camera;
        ComPtr<Catcher> catcher;
        const auto close = [&] {
            if (catcher) catcher->Leave();
            if (camera.source) camera.source->Shutdown();
            camera = {};
            catcher.Reset();
        };
        const auto wait = [&](HRESULT hr) {  // for the next picture
            if (SUCCEEDED(hr)) hr = camera.reader->ReadSample(kStream, 0, nullptr, nullptr, nullptr, nullptr);
            if (SUCCEEDED(hr)) return;
            close();
            if (Gone(hr)) return;  // whoever watches the cameras sees that as well
            if (m_log) m_log(hr == E_ACCESSDENIED ? Text::Get(IDS_LOG_CAMERA_BLOCKED) : Text::Format(IDS_LOG_CAMERA_FAILED, m_name, static_cast<unsigned long>(hr)));
        };
        const HANDLE waits[]{m_end.get(), m_changed.get(), m_arrived.get()};
        for (;;) {
            const DWORD what = WaitForMultipleObjects(static_cast<DWORD>(std::size(waits)), waits, FALSE, INFINITE);
            if (what == WAIT_OBJECT_0 + 1) {
                close();
                std::optional<Offer> order;
                {
                    const std::scoped_lock guard(m_lock);
                    order = m_order;
                }
                if (!order) continue;
                catcher = Microsoft::WRL::Make<Catcher>(m_arrived.get());
                HRESULT hr = Usb::Open(m_path, catcher.Get(), camera);
                if (SUCCEEDED(hr)) hr = Choose(*camera.reader.Get(), *order);
                wait(hr);
            } else if (what == WAIT_OBJECT_0 + 2) {
                const auto caught = catcher ? catcher->Take() : std::nullopt;
                if (!caught) continue;  // of the camera as it was open before
                if (caught->sample) Give(*caught->sample.Get());
                wait(caught->result);
            } else {
                return close();
            }
        }
    }

    // The type of the camera itself, so that nothing is converted.
    static HRESULT Choose(IMFSourceReader& reader, const Offer& order) {
        ComPtr<IMFMediaType> best;
        UINT32 distance = MAXUINT32;
        ComPtr<IMFMediaType> type;
        for (DWORD i = 0; SUCCEEDED(reader.GetNativeMediaType(kStream, i, &type)); ++i) {
            const auto offer = OfferOf(*type.Get());
            if (!offer || offer->format != order.format || offer->width != order.width || offer->height != order.height) continue;
            const UINT32 away = offer->interval > order.interval ? offer->interval - order.interval : order.interval - offer->interval;
            if (away < distance) distance = away, best = type;
        }
        return best ? reader.SetCurrentMediaType(kStream, nullptr, best.Get()) : MF_E_INVALIDMEDIATYPE;
    }

    void Give(IMFSample& sample) {
        ComPtr<IMFMediaBuffer> buffer;
        BYTE* data = nullptr;
        DWORD size = 0;
        if (FAILED(sample.ConvertToContiguousBuffer(&buffer)) || FAILED(buffer->Lock(&data, nullptr, &size))) return;
        {
            const std::scoped_lock guard(m_lock);
            if (m_picture) m_picture({data, size});
        }
        buffer->Unlock();
    }

    const std::wstring m_path, m_name;
    const std::vector<Mode> m_modes;
    const LogFn m_log;
    const KernelHandle m_end{CreateEventW(nullptr, TRUE, FALSE, nullptr)}, m_changed{CreateEventW(nullptr, FALSE, FALSE, nullptr)},
        m_arrived{CreateEventW(nullptr, FALSE, FALSE, nullptr)};
    std::mutex m_lock;  // the two below
    std::optional<Offer> m_order;
    PictureFn m_picture;
    std::jthread m_worker;  // last: it ends before the rest goes
};

// What the camera can do, the largest pictures first. `hr`: whether Windows opened it.
std::vector<Mode> ModesOf(const std::wstring& path, HRESULT& hr) {
    Opened camera;
    std::vector<Mode> modes;
    ComPtr<IMFMediaType> type;
    hr = Open(path, nullptr, camera);
    if (SUCCEEDED(hr))
        for (DWORD i = 0; SUCCEEDED(camera.reader->GetNativeMediaType(kStream, i, &type)); ++i) {
            const auto offer = OfferOf(*type.Get());
            if (!offer) continue;
            auto mode = std::ranges::find_if(modes, [&](const Mode& one) { return one.format == offer->format && one.width == offer->width && one.height == offer->height; });
            if (mode == modes.end()) {
                if (modes.size() == kMostModes) continue;
                mode = modes.insert(modes.end(), {offer->format, static_cast<UINT16>(offer->width), static_cast<UINT16>(offer->height), {}});
            }
            if (mode->intervals.size() < kMostIntervals && !std::ranges::contains(mode->intervals, offer->interval)) mode->intervals.push_back(offer->interval);
        }
    if (camera.source) camera.source->Shutdown();
    for (Mode& mode : modes) std::ranges::sort(mode.intervals);
    std::ranges::stable_sort(modes, std::greater{}, [](const Mode& mode) { return static_cast<UINT32>(mode.width) * mode.height; });
    return modes;
}

std::wstring TextOf(IMFActivate& device, const GUID& key) {
    wchar_t* text = nullptr;
    UINT32 length = 0;
    if (FAILED(device.GetAllocatedString(key, &text, &length))) return {};
    std::wstring copy(text, length);
    CoTaskMemFree(text);
    return copy;
}

constexpr wchar_t kConsent[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\CapabilityAccessManager\\ConsentStore\\webcam";

// What Windows' privacy settings say about cameras: for the computer, for the user, and for desktop apps.
std::wstring Consent() {
    std::wstring all;
    for (const auto& [root, below] : {std::pair{HKEY_LOCAL_MACHINE, L""}, std::pair{HKEY_CURRENT_USER, L""}, std::pair{HKEY_CURRENT_USER, L"\\NonPackaged"}}) {
        wchar_t value[32]{};
        DWORD size = sizeof value;
        if (RegGetValueW(root, (std::wstring(kConsent) + below).c_str(), L"Value", RRF_RT_REG_SZ, nullptr, value, &size) == ERROR_SUCCESS) all += value;
        all += L';';
    }
    return all;
}

// Tells when something changes there, which every use of a camera by any program does as well.
struct ConsentWatch {
    explicit ConsentWatch(HKEY root) {
        if (RegOpenKeyExW(root, kConsent, 0, KEY_NOTIFY, key.put()) == ERROR_SUCCESS) Again();
    }
    void Again() const { RegNotifyChangeKeyValue(key.get(), TRUE, REG_NOTIFY_CHANGE_LAST_SET, changed.get(), TRUE); }
    const KernelHandle changed{CreateEventW(nullptr, FALSE, FALSE, nullptr)};
    RegKey key;
};

}  // namespace

Webcams::Webcams(CameraFn come, CameraFn gone, LogFn log) : m_come(std::move(come)), m_gone(std::move(gone)), m_log(std::move(log)) {
    CM_NOTIFY_FILTER filter{.cbSize = sizeof filter, .FilterType = CM_NOTIFY_FILTER_TYPE_DEVICEINTERFACE};
    filter.u.DeviceInterface.ClassGuid = KSCATEGORY_VIDEO_CAMERA;
    CM_Register_Notification(&filter, m_changed.get(), [](HCMNOTIFICATION, PVOID changed, CM_NOTIFY_ACTION, PCM_NOTIFY_EVENT_DATA, DWORD) -> DWORD {
        SetEvent(changed);
        return ERROR_SUCCESS;
    }, &m_news);
    m_worker = std::jthread([this] { Work(); });
}

Webcams::~Webcams() {
    if (m_news) CM_Unregister_Notification(m_news);
    SetEvent(m_end.get());
}

void Webcams::Work() {
    if (const Media media; media) {
        // Who reads that Windows blocks the camera allows it there, and no device comes or goes because of that.
        const ConsentWatch consents[]{ConsentWatch(HKEY_LOCAL_MACHINE), ConsentWatch(HKEY_CURRENT_USER)};
        const HANDLE waits[]{m_end.get(), m_changed.get(), consents[0].changed.get(), consents[1].changed.get()};
        Look();
        for (DWORD what = 0; (what = WaitForMultipleObjects(static_cast<DWORD>(std::size(waits)), waits, FALSE, INFINITE)) - 1 < std::size(waits) - 1;) {
            if (what > 1) {
                consents[what - 2].Again();
                if (!m_refused || Consent() == m_consent) continue;
            }
            Look();
        }
    }
    for (const auto& [path, camera] : m_cameras) m_gone(camera);
    m_cameras.clear();
}

void Webcams::Look() {
    ComPtr<IMFAttributes> what;
    IMFActivate** devices = nullptr;
    UINT32 count = 0;
    if (FAILED(MFCreateAttributes(&what, 1)) || FAILED(what->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID)) ||
        FAILED(MFEnumDeviceSources(what.Get(), &devices, &count)))
        return;
    std::map<std::wstring, std::wstring> present;  // names by paths
    for (UINT32 i = 0; i < count; ++i) {
        present.emplace(TextOf(*devices[i], MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK), TextOf(*devices[i], MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME));
        devices[i]->Release();
    }
    CoTaskMemFree(devices);

    std::erase_if(m_cameras, [&](const auto& known) {
        const bool gone = !present.contains(known.first);
        if (gone) m_gone(known.second);
        return gone;
    });
    m_consent = Consent();
    bool refused = false;
    for (const auto& [path, name] : present) {
        if (path.empty() || m_cameras.contains(path)) continue;
        HRESULT hr = S_OK;
        std::vector<Mode> modes = ModesOf(path, hr);
        refused |= hr == E_ACCESSDENIED;
        if (FAILED(hr) && hr != E_ACCESSDENIED && !Gone(hr) && m_log) m_log(Text::Format(IDS_LOG_CAMERA_FAILED, name, static_cast<unsigned long>(hr)));
        if (modes.empty()) continue;  // or it has nothing that macOS could read, as the infrared one of Windows Hello
        const auto camera = std::make_shared<Camera>(std::make_unique<Webcam>(path, name, std::move(modes), m_log));
        m_cameras.emplace(path, camera);
        m_come(camera);
    }
    if (!std::exchange(m_refused, refused) && refused && m_log) m_log(Text::Get(IDS_LOG_CAMERA_BLOCKED));
}

}  // namespace WM::Usb
