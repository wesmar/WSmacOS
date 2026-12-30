// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "windows/Waiting.h"
#include "gui/Theme.h"
#include "resources/resource.h"
#include "support/Text.h"
#include "windows/Taskbar.h"
#include <Windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <objbase.h>
#include <algorithm>
#include <map>
#include <memory>
#include <optional>
#include <utility>

namespace WM::Windows {
namespace {

using Microsoft::WRL::ComPtr;

constexpr wchar_t kClass[] = L"WSmacOS.Waiting";
constexpr int kWidth = 360, kHeight = 232, kIcon = 96;  // in units of 1/96 inch
constexpr UINT_PTR kFrame = 1, kDelay = 2, kPatience = 3;
constexpr UINT kFrameMs = 16, kDelayMs = 350, kPatienceMs = 25'000,
               kLongPatienceMs = 180'000;  // a program that macOS has opened need not have a window, and macOS may never be ready
constexpr ULONGLONG kRoundMs = 1800;

struct Tools {
    ComPtr<ID2D1Factory> direct2d;
    ComPtr<IDWriteFactory> write;
    ComPtr<IWICImagingFactory> images;

    static std::optional<Tools> Make() {
        Tools tools;
        if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, tools.direct2d.GetAddressOf())) ||
            FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(tools.write.GetAddressOf()))) ||
            FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(tools.images.GetAddressOf()))))
            return {};
        return tools;
    }
};

float Eased(float t) { return t < 0.5f ? 4 * t * t * t : 1 - (2 - 2 * t) * (2 - 2 * t) * (2 - 2 * t) / 2; }

}  // namespace

struct Waiting::Card {
    Card(const Tools& tools, const std::wstring& app, const std::filesystem::path& machine, bool ready) : tools(tools), ready(ready) {
        POINT at;
        GetCursorPos(&at);
        const HMONITOR monitor = MonitorFromPoint(at, MONITOR_DEFAULTTONEAREST);
        MONITORINFO info{sizeof info};
        GetMonitorInfoW(monitor, &info);
        // Made there, it has the DPI of that screen.
        const HWND made = CreateWindowExW(
            WS_EX_APPWINDOW, kClass, L"", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, info.rcWork.left, info.rcWork.top, 0, 0, nullptr, nullptr,
            GetModuleHandleW(nullptr), this);
        if (!made) return;
        dressed = Dress(made, app, {}, machine);
        SetWindowTextW(made, dressed.name.c_str());
        Ui::ApplyBackdrop(made);
        const UINT dpi = GetDpiForWindow(made);
        RECT size{0, 0, MulDiv(kWidth, static_cast<int>(dpi), USER_DEFAULT_SCREEN_DPI), MulDiv(kHeight, static_cast<int>(dpi), USER_DEFAULT_SCREEN_DPI)};
        AdjustWindowRectExForDpi(&size, static_cast<DWORD>(GetWindowLongPtrW(made, GWL_STYLE)), FALSE, WS_EX_APPWINDOW, dpi);
        const int width = size.right - size.left, height = size.bottom - size.top;
        SetWindowPos(
            made, nullptr, (info.rcWork.left + info.rcWork.right - width) / 2, (info.rcWork.top + info.rcWork.bottom - height) / 2, width, height,
            SWP_NOZORDER | SWP_NOACTIVATE);
        SetTimer(made, kDelay, kDelayMs, nullptr);
    }
    ~Card() {
        if (window) DestroyWindow(window);
    }
    Card(const Card&) = delete;
    Card& operator=(const Card&) = delete;

    void Now(bool isReady) {
        ready = isReady;
        if (window) SetTimer(window, kPatience, ready ? kPatienceMs : kLongPatienceMs, nullptr);
    }

    void Paint() {
        RECT inside{};
        GetClientRect(window, &inside);
        const UINT dpi = GetDpiForWindow(window);
        if (!target) {
            const auto properties = D2D1::RenderTargetProperties(
                D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(), static_cast<float>(dpi), static_cast<float>(dpi));
            if (FAILED(tools.direct2d->CreateHwndRenderTarget(
                    properties, D2D1::HwndRenderTargetProperties(window, D2D1::SizeU(inside.right, inside.bottom)), target.ReleaseAndGetAddressOf())))
                return;
            icon.Reset();
            LoadIcon();
        }
        target->BeginDraw();
        target->Clear(Ui::Color::OpaqueBase);
        const float middle = kWidth / 2.0f, left = middle - kIcon / 2.0f;
        if (icon) target->DrawBitmap(icon.Get(), D2D1::RectF(left, 24, left + kIcon, 24 + kIcon), 1, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        Write(dressed.name, 20, DWRITE_FONT_WEIGHT_SEMI_BOLD, 128, Ui::Color::Text);
        Write(ready ? Text::Format(IDS_LOG_APP_OPEN, dressed.name) : Text::Get(IDS_CURTAIN), 14, DWRITE_FONT_WEIGHT_NORMAL, 160, Ui::Color::Text2);
        // A bar that runs on and on: nobody knows how long it will take.
        const float from = 60, to = kWidth - 60.0f, part = static_cast<float>(GetTickCount64() % kRoundMs) / static_cast<float>(kRoundMs);
        const float head = Eased(std::min(1.0f, part * 1.5f)), tail = Eased(std::max(0.0f, part * 1.5f - 0.5f));
        Bar(from, to, Ui::Color::Track);
        Bar(from + (to - from) * tail, from + (to - from) * head, Ui::Color::Accent);
        if (target->EndDraw() == D2DERR_RECREATE_TARGET) target.Reset();
    }

    static LRESULT CALLBACK Heard(HWND window, UINT message, WPARAM first, LPARAM second) {
        if (message == WM_NCCREATE) {
            auto* const made = static_cast<Card*>(reinterpret_cast<const CREATESTRUCTW*>(second)->lpCreateParams);
            made->window = window;
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(made));
        }
        auto* const card = reinterpret_cast<Card*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (!card) return DefWindowProcW(window, message, first, second);
        switch (message) {
        case WM_TIMER:
            if (first == kPatience) {
                DestroyWindow(window);
                return 0;
            }
            if (first == kDelay) {
                KillTimer(window, kDelay);
                SetTimer(window, kFrame, kFrameMs, nullptr);
                ShowWindow(window, SW_SHOW);
                SetForegroundWindow(window);
            }
            if (!IsIconic(window)) card->Paint();
            return 0;
        case WM_PAINT:
            ValidateRect(window, nullptr);
            card->Paint();
            return 0;
        case WM_ERASEBKGND: return 1;
        case WM_SIZE:
            if (card->target && first != SIZE_MINIMIZED) (void)card->target->Resize(D2D1::SizeU(LOWORD(second), HIWORD(second)));
            return 0;
        case WM_DPICHANGED: {
            const RECT& place = *reinterpret_cast<const RECT*>(second);
            card->target.Reset();
            SetWindowPos(window, nullptr, place.left, place.top, place.right - place.left, place.bottom - place.top, SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }
        case WM_SETTINGCHANGE:
            Ui::ApplyBackdrop(window);
            return 0;
        case WM_NCDESTROY:
            SetWindowLongPtrW(window, GWLP_USERDATA, 0);
            card->target.Reset();
            card->window = nullptr;
            break;
        }
        return DefWindowProcW(window, message, first, second);
    }

    const Tools& tools;
    HWND window = nullptr;  // none any more after the person has closed it
    Dressed dressed;
    bool ready;

private:
    void LoadIcon() {
        ComPtr<IWICBitmapDecoder> decoder;
        ComPtr<IWICBitmapFrameDecode> frame;
        ComPtr<IWICFormatConverter> converter;
        if (dressed.icon.empty() ||
            FAILED(
                tools.images->CreateDecoderFromFilename(dressed.icon.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, decoder.GetAddressOf())) ||
            FAILED(decoder->GetFrame(0, frame.GetAddressOf())) || FAILED(tools.images->CreateFormatConverter(converter.GetAddressOf())) ||
            FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)))
            return;
        (void)target->CreateBitmapFromWicBitmap(converter.Get(), nullptr, icon.GetAddressOf());
    }
    void Write(const std::wstring& text, float size, DWRITE_FONT_WEIGHT weight, float top, const D2D1_COLOR_F& color) {
        ComPtr<IDWriteTextFormat> format;
        ComPtr<IDWriteInlineObject> dots;
        ComPtr<ID2D1SolidColorBrush> brush;
        if (FAILED(tools.write->CreateTextFormat(
                L"Segoe UI", nullptr, weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"", format.GetAddressOf())) ||
            FAILED(target->CreateSolidColorBrush(color, brush.GetAddressOf())))
            return;
        format->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        constexpr DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        if (SUCCEEDED(tools.write->CreateEllipsisTrimmingSign(format.Get(), dots.GetAddressOf()))) format->SetTrimming(&trimming, dots.Get());
        target->DrawTextW(
            text.c_str(), static_cast<UINT32>(text.size()), format.Get(), D2D1::RectF(16, top, kWidth - 16.0f, top + 2 * size), brush.Get(),
            D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
    }
    void Bar(float from, float to, const D2D1_COLOR_F& color) {
        ComPtr<ID2D1SolidColorBrush> brush;
        if (to > from && SUCCEEDED(target->CreateSolidColorBrush(color, brush.GetAddressOf())))
            target->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(from, 200, to, 203), 1.5f, 1.5f), brush.Get());
    }

    ComPtr<ID2D1HwndRenderTarget> target;
    ComPtr<ID2D1Bitmap> icon;
};

Waiting::Waiting(std::filesystem::path machine) : m_machine(std::move(machine)) {}

Waiting::~Waiting() {
    Change([&] { return m_end = true; });
    if (m_thread.joinable()) m_thread.join();
}

void Waiting::Change(auto&& change) {
    {
        const std::scoped_lock guard(m_lock);
        if (!change()) return;
        if (!m_end && !m_apps.empty() && !m_thread.joinable()) m_thread = std::thread([this] { Run(); });
    }
    SetEvent(m_change.get());
}

void Waiting::For(const std::wstring& app) {
    Change([&] { return m_apps.insert(app).second; });
}
void Waiting::Over(const std::wstring& app) {
    Change([&] { return m_apps.erase(app) != 0; });
}
void Waiting::OverAll() {
    Change([&] { return !std::exchange(m_apps, {}).empty(); });
}
void Waiting::Ready(bool ready) {
    Change([&] { return std::exchange(m_ready, ready) != ready; });
}

void Waiting::Run() {
    SetThreadDescription(GetCurrentThread(), L"WSmacOS waits with the person");
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return;
    const ScopeExit com([] { CoUninitialize(); });
    const auto tools = Tools::Make();
    if (!tools) return;
    WNDCLASSW type{};
    type.lpfnWndProc = Card::Heard;
    type.hInstance = GetModuleHandleW(nullptr);
    type.hCursor = LoadCursorW(nullptr, IDC_APPSTARTING);
    type.lpszClassName = kClass;
    RegisterClassW(&type);

    std::map<std::wstring, std::unique_ptr<Card>> cards;
    const HANDLE change = m_change.get();
    for (bool ready = false;;) {
        std::set<std::wstring> apps;
        {
            const std::scoped_lock guard(m_lock);
            if (m_end) return;
            apps = m_apps;
            if (ready != m_ready)
                for (const auto& [app, card] : cards) card->Now(m_ready);
            ready = m_ready;
        }
        std::erase_if(cards, [&](const auto& one) { return !apps.contains(one.first); });
        for (const std::wstring& app : apps)
            if (const auto [card, fresh] = cards.try_emplace(app); fresh) {
                card->second = std::make_unique<Card>(*tools, app, m_machine, ready);
                card->second->Now(ready);
            }
        if (MsgWaitForMultipleObjectsEx(1, &change, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE) == WAIT_OBJECT_0) continue;
        // The change is looked for after each message: several of these windows can draw so much that there is always another one.
        for (MSG message; WaitForSingleObject(change, 0) == WAIT_TIMEOUT && PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE);) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
}

}  // namespace WM::Windows
