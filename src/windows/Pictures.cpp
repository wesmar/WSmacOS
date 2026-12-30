// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "windows/Pictures.h"
#include "support/Text.h"
#include <d2d1helper.h>
#include <d3d11_4.h>
#include <d3dcompiler.h>
#include <dcomp.h>
#include <dxgi1_3.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <iterator>
#include <ranges>
#include <span>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "dcomp.lib")

namespace WM::Windows {
namespace {

using Microsoft::WRL::ComPtr;

constexpr UINT kStep = 256;     // the textures of the cuts grow in such steps, not with each pixel
constexpr UINT kMost = 256;     // windows that are compared at a time; those after them are drawn without
constexpr UINT kBind = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
constexpr DWORD kPatienceMs = 5000;  // for a last cut
constexpr int kSame = 3;        // a pixel that differs by no more is the same one
constexpr double kOutline = 3;  // pixels at the edge of a window that may be its outline
constexpr UINT kShelf = 128;    // the grey that the helper lays under the menu bar

constexpr char kShaders[] = R"(
cbuffer Window : register(b0) { uint2 size; uint kind; uint index; uint2 corner; uint margin; float radius; float4 ink; float4 paper; };
Texture2D<float4> cut : register(t0);
Texture2D<float4> frame : register(t1);
RWBuffer<uint> differs : register(u0);

float4 Whole(uint id : SV_VertexID) : SV_Position { return float4(id == 1 ? 3 : -1, id == 2 ? -3 : 1, 0, 1); }

uint Along(uint at, uint size, uint corner) {
    const uint far = size - 1 - at;
    if (min(at, far) >= corner) return margin + corner - 1;
    return at <= far ? margin + at : margin + 2 * corner - 1 - far;
}

float Share(uint2 p) { return corner.x == 0 ? 1 : frame.Load(uint3(Along(p.x, size.x, corner.x), Along(p.y, size.y, corner.y), 0)).a; }

float4 Paint(float4 at : SV_Position) : SV_Target {
    const uint2 p = uint2(at.xy);
    const float3 color = cut.Load(uint3(p, 0)).rgb;
    float share = 1;
    if (kind == 2) {
        const float3 away = color - 128.0 / 255, part = away > 0 ? away * (255.0 / 127) : away * (-255.0 / 128);
        const float2 q = abs(at.xy - size * 0.5) - size * 0.5 + radius;
        const float round = saturate(0.5 + radius - length(max(q, 0)) - min(max(q.x, q.y), 0));
        const float4 mixed = lerp(paper, ink, saturate(max(part.r, max(part.g, part.b))));
        return float4(mixed.rgb * mixed.a, mixed.a) * round;
    }
    if (kind == 1) share = saturate(max(color.r, max(color.g, color.b)) * 8);
    else share = Share(p);
    if (kind == 3) {  // what the round corner leaves free goes on as the row does beside it, from behind the line around the window
        const uint2 far = size - 1 - p;
        uint2 beside = p;
        if (all(min(p, far) < corner)) {
            const int inward = p.x < far.x ? 1 : -1;
            for (uint i = 0; i < corner.x && (Share(beside) < 1 || Share(uint2(clamp(int(beside.x) - inward, 0, int(size.x) - 1), p.y)) < 1); ++i) beside.x += inward;
        }
        return float4(cut.Load(uint3(beside, 0)).rgb, 1);
    }
    return float4(min(color, share), share);
}

[numthreads(8, 8, 1)] void Differ(uint2 p : SV_DispatchThreadID) {
    if (all(p < size) && any(cut.Load(uint3(p, 0)).rgb != frame.Load(uint3(p, 0)).rgb)) differs[index] = 1;
})";

struct Constants {
    UINT width, height, kind, index;
    UINT across, down, margin;
    float radius;
    std::array<float, 4> ink, paper;
};

std::array<float, 4> Float(COLORREF color) { return {GetRValue(color) / 255.0f, GetGValue(color) / 255.0f, GetBValue(color) / 255.0f, 1.0f}; }

ComPtr<ID3DBlob> Compile(const char* name, const char* kind) {
    ComPtr<ID3DBlob> code, errors;
    (void)D3DCompile(
        kShaders, sizeof kShaders - 1, nullptr, nullptr, nullptr, name, kind, D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors);
    return code;
}

int Channel(std::uint32_t pixel, int which) { return static_cast<int>(pixel >> 8 * which & 0xFF); }
int Apart(std::uint32_t a, std::uint32_t b) {
    return std::max({std::abs(Channel(a, 0) - Channel(b, 0)), std::abs(Channel(a, 1) - Channel(b, 1)), std::abs(Channel(a, 2) - Channel(b, 2))});
}

}  // namespace

std::shared_ptr<const Frame> Frame::Round(double radius) {
    constexpr int kSamples = 16;  // of a pixel, each way
    auto frame = std::make_shared<Frame>();
    const auto side = frame->across = frame->down = static_cast<std::uint32_t>(std::ceil(std::max(radius, 1.0)));
    const std::size_t row = std::size_t{side} * 2;
    frame->pixels.resize(row * row);
    for (std::uint32_t y = 0; y < side; ++y)
        for (std::uint32_t x = 0; x < side; ++x) {
            int inside = 0;
            for (int i = 0; i < kSamples * kSamples; ++i) {
                const double right = radius - x - (i % kSamples + 0.5) / kSamples, below = radius - y - (i / kSamples + 0.5) / kSamples;
                inside += right < 0 || below < 0 || std::hypot(right, below) <= radius;
            }
            const auto share = static_cast<std::uint32_t>(std::lround(inside * 255.0 / (kSamples * kSamples))) << 24;
            for (const std::size_t to : {std::size_t{y}, row - 1 - y})
                for (const std::size_t across : {std::size_t{x}, row - 1 - x}) frame->pixels[to * row + across] = share;
        }
    return frame;
}

std::shared_ptr<const Frame> Frame::Weigh(
    const Image& black, const Image& white, const Image& again, std::uint32_t margin, std::uint32_t corner, double radius) {
    if (black.width != white.width || black.height != white.height || black.width != again.width || black.height != again.height || black.width <= 2 * margin ||
        black.height <= 2 * margin)
        return nullptr;
    auto frame = std::make_shared<Frame>();
    const std::uint32_t width = black.width - 2 * margin, height = black.height - 2 * margin;
    frame->margin = margin;
    frame->across = corner && width >= 2 * corner ? corner : (width + 1) / 2;
    frame->down = corner && height >= 2 * corner ? corner : (height + 1) / 2;
    const std::uint32_t half = margin + frame->across, row = 2 * half, upper = margin + frame->down, rows = 2 * upper;
    const auto share = [&](std::uint32_t x, std::uint32_t y) {
        const std::uint32_t dark = black.At(x, y), light = white.At(x, y);
        int through = 0;
        for (int i = 0; i < 3; ++i) through += Channel(light, i) - Channel(dark, i);
        return std::clamp(255 - (through + 1) / 3, 0, 255);
    };
    // Glass lets something of the sheets through, also in the middle of the window. There, it is all window: that is the measure,
    // for each corner where the most comes through, since a button or a letter in it lets nothing through.
    int measures[2][2];
    for (const bool below : {false, true})
        for (const bool right : {false, true}) {
            int& all = measures[below][right] = 256;
            std::uint32_t atX = 0, atY = 0;
            const auto look = [&](std::uint32_t inX, std::uint32_t inY) {
                const std::uint32_t x = right ? black.width - 1 - inX : inX, y = below ? black.height - 1 - inY : inY;
                if (const int here = share(x, y); here < all) {
                    all = here;
                    atX = x;
                    atY = y;
                }
            };
            for (std::uint32_t inX = margin + frame->across * 2 / 5; inX < half; ++inX) look(inX, upper - 1);
            for (std::uint32_t inY = margin + frame->down * 2 / 5; inY < upper; ++inY) look(half - 1, inY);
            if (all < 16 || (all < 255 - kSame && Apart(black.At(atX, atY), again.At(atX, atY)) > kSame)) return nullptr;  // it is still coming
        }
    frame->pixels.resize(std::size_t{row} * rows);
    for (std::uint32_t j = 0; j < rows; ++j)
        for (std::uint32_t i = 0; i < row; ++i) {
            const bool right = i >= half, below = j >= upper;
            const std::uint32_t x = right ? black.width - (row - i) : i, y = below ? black.height - (rows - j) : j;
            int covered = share(x, y);
            if (i >= margin && i < row - margin && j >= margin && j < rows - margin) {
                const int all = measures[below][right];
                // Inside of its outline everything is window, also where macOS has painted a title with glass.
                const double inX = std::min(x - margin, black.width - margin - 1 - x) + 0.5, inY = std::min(y - margin, black.height - margin - 1 - y) + 0.5;
                const bool solid = radius > 0 && std::min(inX, inY) > kOutline &&
                                   (inX > radius || inY > radius || std::hypot(radius - inX, radius - inY) < radius - kOutline);
                if (solid && covered < 16) return nullptr;  // macOS has not painted that yet
                // The shadow beside it is no glass, and at the upper corners macOS leaves a few points of it out: there it goes on.
                const int shadow = std::max(share(x, below ? black.height - margin : margin - 1), share(right ? black.width - margin : margin - 1, y));
                const std::uint32_t inside = std::max(std::min(x - margin, black.width - margin - 1 - x), std::min(y - margin, black.height - margin - 1 - y));
                if (solid) covered = 255;
                else if (!covered && inside < corner / 8) covered = shadow;
                else if (covered > shadow && shadow < all)
                    covered = std::min(255, shadow + ((covered - shadow) * (255 - shadow) + (all - shadow) / 2) / (all - shadow));
            }
            if (covered < 255 - kSame && Apart(black.At(x, y), again.At(x, y)) > kSame) return nullptr;
            std::uint32_t pixel = static_cast<std::uint32_t>(covered) << 24;
            for (int k = 0; k < 3; ++k) pixel |= static_cast<std::uint32_t>(std::min(covered, Channel(black.At(x, y), k))) << 8 * k;
            frame->pixels[std::size_t{j} * row + i] = pixel;
        }
    return frame;
}

struct Pictures::Card {
    ComPtr<ID3D11Device1> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11DeviceContext4> context4;
    ComPtr<IDXGIFactory2> factory;
    ComPtr<IDCompositionDevice> composition;
    ComPtr<ID3D11VertexShader> whole;
    ComPtr<ID3D11PixelShader> paint;
    ComPtr<ID3D11ComputeShader> differ;
    ComPtr<ID3D11Buffer> constants, differs, answers;
    ComPtr<ID3D11UnorderedAccessView> differing;
    ComPtr<ID3D11Fence> fence;
    UINT64 count = 0;

    HRESULT Open(IDXGIAdapter* adapter) {
        ComPtr<ID3D11Device> made;
        ComPtr<ID3D11Device5> device5;
        ComPtr<IDXGIDevice> dxgi;
        ComPtr<IDXGIAdapter> own;
        HRESULT hr = D3D11CreateDevice(
            adapter, adapter ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
            &made, nullptr, &context);
        if (SUCCEEDED(hr)) hr = made.As(&device);
        if (SUCCEEDED(hr)) hr = made.As(&dxgi);
        if (SUCCEEDED(hr)) hr = made.As(&device5);
        if (SUCCEEDED(hr)) hr = context.As(&context4);
        if (SUCCEEDED(hr)) hr = device5->CreateFence(0, D3D11_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence));
        if (SUCCEEDED(hr)) hr = dxgi->GetAdapter(&own);
        if (SUCCEEDED(hr)) hr = own->GetParent(IID_PPV_ARGS(&factory));
        if (SUCCEEDED(hr)) hr = DCompositionCreateDevice(dxgi.Get(), IID_PPV_ARGS(&composition));
        if (FAILED(hr)) return hr;
        const auto vertex = Compile("Whole", "vs_5_0"), pixel = Compile("Paint", "ps_5_0"), compute = Compile("Differ", "cs_5_0");
        if (!vertex || !pixel || !compute) return E_FAIL;
        hr = device->CreateVertexShader(vertex->GetBufferPointer(), vertex->GetBufferSize(), nullptr, &whole);
        if (SUCCEEDED(hr)) hr = device->CreatePixelShader(pixel->GetBufferPointer(), pixel->GetBufferSize(), nullptr, &paint);
        if (SUCCEEDED(hr)) hr = device->CreateComputeShader(compute->GetBufferPointer(), compute->GetBufferSize(), nullptr, &differ);
        const CD3D11_BUFFER_DESC room(sizeof(Constants), D3D11_BIND_CONSTANT_BUFFER), flags(kMost * sizeof(UINT), D3D11_BIND_UNORDERED_ACCESS),
            readable(kMost * sizeof(UINT), 0, D3D11_USAGE_STAGING, D3D11_CPU_ACCESS_READ);
        if (SUCCEEDED(hr)) hr = device->CreateBuffer(&room, nullptr, &constants);
        if (SUCCEEDED(hr)) hr = device->CreateBuffer(&flags, nullptr, &differs);
        if (SUCCEEDED(hr)) hr = device->CreateBuffer(&readable, nullptr, &answers);
        const CD3D11_UNORDERED_ACCESS_VIEW_DESC numbers(differs.Get(), DXGI_FORMAT_R32_UINT, 0, kMost);
        if (SUCCEEDED(hr)) hr = device->CreateUnorderedAccessView(differs.Get(), &numbers, &differing);
        return hr;
    }
    // `event` comes once the card has done everything up to here.
    HRESULT After(HANDLE event) {
        HRESULT hr = context4->Signal(fence.Get(), ++count);
        context->Flush();
        return SUCCEEDED(hr) ? fence->SetEventOnCompletion(count, event) : hr;
    }
    HRESULT Finish() {
        const KernelHandle done(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        if (!done) return HRESULT_FROM_WIN32(GetLastError());
        const HRESULT hr = After(done.get());
        return FAILED(hr) ? hr : WaitForSingleObject(done.get(), kPatienceMs) == WAIT_OBJECT_0 ? S_OK : DXGI_ERROR_WAIT_TIMEOUT;
    }
};

// The library has a share in it for as long as it draws: a card that hangs may finish when the windows are gone.
struct Pictures::Landing {
    KernelHandle done;
    std::atomic<std::uint64_t> size = 0;  // of the picture that was cut: width, height. 0: the card failed
};

struct Pictures::Surface {
    explicit Surface(Gpu::GraphicsDevice& graphics) : graphics(graphics) {}
    ~Surface() { Forget(); }
    Surface(const Surface&) = delete;
    Surface& operator=(const Surface&) = delete;
    void Forget() {
        for (Cut& cut : cuts) {
            if (cut.target) graphics.Forget(std::exchange(cut.target, nullptr));
            cut.view.Reset();
            cut.texture.Reset();
        }
        known = false;
    }

    struct Cut {
        RvgCutTarget* target = nullptr;
        ComPtr<ID3D11Texture2D> texture;
        ComPtr<ID3D11ShaderResourceView> view;
    };
    Gpu::GraphicsDevice& graphics;
    std::array<Cut, 2> cuts;             // the one that the library draws into, and the one whose picture is in the window
    int next = 0;                        // which is the first of these
    bool known = false;                  // the other one has a picture
    UINT roomWidth = 0, roomHeight = 0;  // of both
    ComPtr<IDCompositionTarget> place, around;
    ComPtr<IDCompositionVisual> visual, shade;
    D2D1_SIZE_F scale{1, 1};  // of the visual
    ComPtr<IDXGISwapChain1> chain;
    UINT width = 0, height = 0;                    // of the chain
    ComPtr<ID3D11ShaderResourceView> edge;         // `frame` as a texture
    std::shared_ptr<const Frame> frame, shadeFrame;
    UINT shadeWidth = 0, shadeHeight = 0;
    std::array<ComPtr<IDCompositionVisual>, 8> pieces;  // of the shade: corners, then top, bottom, left, right
};

Pictures::Pictures(Gpu::GraphicsDevice& graphics, LogFn log) : m_graphics(graphics), m_log(std::move(log)) {}

Pictures::~Pictures() {
    if (m_end) SetEvent(m_end.get());
    if (m_thread.joinable()) m_thread.join();
}

Result<> Pictures::Open() {
    m_end.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    m_landing = std::make_shared<Landing>();
    for (KernelHandle* event : {&m_shown, &m_changed, &m_landing->done, &m_compared, &m_drawn}) event->reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    if (!m_end || !m_shown || !m_changed || !m_landing->done || !m_compared || !m_drawn) return Fail(ErrorText(L"CreateEvent", GetLastError()));
    m_thread = std::jthread([this] { Work(); });
    return {};
}

void Pictures::Set(std::uint32_t id, Look look) {
    {
        const std::scoped_lock guard(m_lock);
        Entry& entry = m_entries[id];
        if (entry.look == look) return;
        entry.look = std::move(look);
        entry.changed = true;
    }
    SetEvent(m_changed.get());
}

void Pictures::Drop(std::uint32_t id) {
    {
        const std::scoped_lock guard(m_lock);
        if (auto entry = m_entries.extract(id); entry && entry.mapped().surface) m_leaving.push_back(std::move(entry.mapped().surface));
    }
    SetEvent(m_changed.get());
}

void Pictures::Read(const RECT& part, std::uint64_t after, std::function<void(Image)> done) {
    {
        const std::scoped_lock guard(m_lock);
        m_request = Request{part, after, std::move(done)};
    }
    SetEvent(m_changed.get());
}

void Pictures::Work() {
    SetThreadDescription(GetCurrentThread(), L"WSmacOS pictures of windows");
    m_graphics.WatchSecond(m_shown.get());
    enum : DWORD { kEnd, kDone, kCompared, kDrawn, kShown, kChanged };
    const HANDLE events[]{m_end.get(), m_landing->done.get(), m_compared.get(), m_drawn.get(), m_shown.get(), m_changed.get()};
    bool wanted = false, busy = false;  // the library must not draw into a texture that Direct3D still reads
    for (DWORD event; (event = WaitForMultipleObjects(static_cast<DWORD>(std::size(events)), events, FALSE, INFINITE) - WAIT_OBJECT_0) != kEnd &&
                      event < std::size(events);) {
        switch (event) {
        case kDone:
            m_flying = false;
            busy = Compare(); break;
        case kCompared: busy = Show(true); break;
        case kDrawn: busy = false; break;
        case kShown: ++m_serial; [[fallthrough]];
        default: wanted = true;
        }
        if (wanted && !busy) {
            wanted = false;
            busy = Cut();
        }
    }
    m_graphics.WatchSecond(nullptr);
    if (m_flying && WaitForSingleObject(m_landing->done.get(), kPatienceMs) != WAIT_OBJECT_0) {
        // It must not lose what it draws into, so that stays until the program ends.
        if (m_log) m_log(L"windows: the graphics card still draws, its textures are left to it");
        (void)new std::pair(std::move(m_cutting), std::move(m_reading));
    }
    m_cutting.clear();
    m_reading.reset();
    const std::scoped_lock guard(m_lock);
    m_leaving.clear();
    m_entries.clear();
}

bool Pictures::Cut() {
    std::vector<Entry> entries;
    std::vector<std::shared_ptr<Surface>> leaving;
    {
        const std::scoped_lock guard(m_lock);
        leaving.swap(m_leaving);
        for (auto& [id, entry] : m_entries) {
            if (!entry.look.live || !entry.look.width || !entry.look.height) continue;
            if (!entry.surface) entry.surface = std::make_shared<Surface>(m_graphics);
            entries.push_back(entry);
            entry.changed = false;
        }
        if (m_request && m_serial > m_request->after) m_answering = std::exchange(m_request, std::nullopt);
    }
    leaving.clear();  // here nobody draws
    if (entries.empty() && !m_answering) return false;
    const auto refuse = [&](const std::wstring& why) {
        if (!std::exchange(m_told, true) && m_log) m_log(L"windows: " + why);
        return false;
    };
    if (!m_card) {
        auto card = std::make_unique<Card>();
        if (const HRESULT hr = card->Open(m_graphics.Adapter().Get()); FAILED(hr)) return refuse(ErrorText(L"Direct3D 11", static_cast<unsigned long>(hr)));
        m_card = std::move(card);
    }
    // A window may be gone already, which is no reason for the others to wait.
    std::erase_if(entries, [&](const Entry& entry) {
        const auto ready = IsWindow(entry.look.window) ? Prepare(entry.look, *entry.surface) : Result<>{};
        if (!ready && IsWindow(entry.look.window)) (void)refuse(ready.error());
        return !ready || !entry.surface->cuts[entry.surface->next].target;
    });
    std::vector<RvgCut> cuts;
    for (const Entry& entry : entries) cuts.push_back({entry.surface->cuts[entry.surface->next].target, entry.look.x, entry.look.y});
    if (m_answering) {
        if (!m_reading) m_reading = std::make_shared<Surface>(m_graphics);
        const RECT& part = m_answering->part;
        if (Prepare({.width = static_cast<UINT>(part.right - part.left), .height = static_cast<UINT>(part.bottom - part.top)}, *m_reading))
            cuts.push_back({m_reading->cuts[0].target, static_cast<UINT>(part.left), static_cast<UINT>(part.top)});
        else m_answering.reset();
    }
    if (cuts.empty()) return false;
    m_cutting = std::move(entries);
    m_cutSerial = m_serial;
    auto landing = std::make_unique<std::shared_ptr<Landing>>(m_landing);
    const bool begun = m_graphics.CutSecond(cuts, [](void* context, std::uint32_t width, std::uint32_t height) {
        const std::unique_ptr<std::shared_ptr<Landing>> own(static_cast<std::shared_ptr<Landing>*>(context));
        (*own)->size = static_cast<std::uint64_t>(width) << 32 | height;
        SetEvent((*own)->done.get());
    }, landing.get());
    if (begun) {
        (void)landing.release();
        return m_flying = true;
    }
    // The display shows nothing yet. What waited for this picture waits for the next one.
    const std::scoped_lock guard(m_lock);
    for (const Entry& entry : m_cutting)
        for (auto& [id, own] : m_entries)
            if (own.surface == entry.surface) own.changed |= entry.changed;
    if (m_answering && !m_request) {
        m_request = std::move(m_answering);
        m_request->after = m_serial;
    }
    m_answering.reset();
    m_cutting.clear();
    return false;
}

Result<> Pictures::Prepare(const Look& look, Surface& surface) const {
    HRESULT hr = S_OK;
    const auto failed = [&](const wchar_t* what) { return Fail(ErrorText(what, static_cast<unsigned long>(hr))); };
    ID3D11Device1& device = *m_card->device.Get();
    if (look.window && !surface.chain) {
        const DXGI_SWAP_CHAIN_DESC1 kind{
            .Width = look.width,
            .Height = look.height,
            .Format = DXGI_FORMAT_B8G8R8A8_UNORM,
            .Stereo = FALSE,
            .SampleDesc = {1, 0},
            .BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT,
            .BufferCount = 2,
            .Scaling = DXGI_SCALING_STRETCH,
            .SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD,
            .AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED,
            .Flags = 0};
        hr = m_card->factory->CreateSwapChainForComposition(&device, &kind, nullptr, &surface.chain);
        if (SUCCEEDED(hr)) hr = m_card->composition->CreateTargetForHwnd(look.window, TRUE, &surface.place);
        if (SUCCEEDED(hr)) hr = m_card->composition->CreateVisual(&surface.visual);
        if (SUCCEEDED(hr)) hr = surface.visual->SetContent(surface.chain.Get());
        if (SUCCEEDED(hr)) hr = surface.place->SetRoot(surface.visual.Get());
        if (SUCCEEDED(hr)) hr = m_card->composition->Commit();
        if (FAILED(hr)) {
            surface.chain.Reset();
            return failed(L"DirectComposition");
        }
        surface.width = look.width;
        surface.height = look.height;
    }
    if (surface.roomWidth < look.width || surface.roomHeight < look.height || !surface.cuts[0].target) {
        surface.Forget();
        surface.roomWidth = (look.width + kStep - 1) / kStep * kStep;
        surface.roomHeight = (look.height + kStep - 1) / kStep * kStep;
        const CD3D11_TEXTURE2D_DESC kind(
            DXGI_FORMAT_B8G8R8A8_UNORM, surface.roomWidth, surface.roomHeight, 1, 1, kBind, D3D11_USAGE_DEFAULT, 0, 1, 0,
            D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE);
        for (Surface::Cut& cut : std::span(surface.cuts).first(look.window ? 2 : 1)) {
            ComPtr<IDXGIResource1> shared;
            KernelHandle handle;
            hr = device.CreateTexture2D(&kind, nullptr, &cut.texture);
            if (SUCCEEDED(hr)) hr = cut.texture.As(&shared);
            if (SUCCEEDED(hr)) hr = shared->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, nullptr, handle.put());
            if (SUCCEEDED(hr)) hr = device.CreateShaderResourceView(cut.texture.Get(), nullptr, &cut.view);
            // Direct3D clears a new texture at its first use, which would be after the library has drawn into it: a window whose
            // picture does not change any more would stay black. So the first use is here, and it is over before the library comes.
            ComPtr<ID3D11RenderTargetView> whole;
            if (SUCCEEDED(hr)) hr = device.CreateRenderTargetView(cut.texture.Get(), nullptr, &whole);
            if (SUCCEEDED(hr)) {
                constexpr float kNothing[4]{};
                m_card->context->ClearRenderTargetView(whole.Get(), kNothing);
                hr = m_card->Finish();
            }
            if (FAILED(hr)) {
                surface.Forget();
                return failed(L"ID3D11Texture2D");
            }
            auto target = m_graphics.MakeTarget(handle.get(), surface.roomWidth, surface.roomHeight, kBind);
            if (!target) {
                surface.Forget();
                return Fail(target.error());
            }
            cut.target = *target;
        }
        surface.next = 0;
    }
    if (look.frame && look.frame != surface.frame) {
        const Frame& frame = *look.frame;
        const UINT row = 2 * (frame.margin + frame.across);
        const CD3D11_TEXTURE2D_DESC kind(
            DXGI_FORMAT_B8G8R8A8_UNORM, row, 2 * (frame.margin + frame.down), 1, 1, D3D11_BIND_SHADER_RESOURCE, D3D11_USAGE_IMMUTABLE);
        const D3D11_SUBRESOURCE_DATA pixels{frame.pixels.data(), row * 4, 0};
        ComPtr<ID3D11Texture2D> texture;
        hr = device.CreateTexture2D(&kind, &pixels, &texture);
        if (SUCCEEDED(hr)) hr = device.CreateShaderResourceView(texture.Get(), nullptr, surface.edge.ReleaseAndGetAddressOf());
        if (FAILED(hr)) return failed(L"ID3D11Texture2D");
        surface.frame = look.frame;
    }
    return {};
}

bool Pictures::Compare() {
    const std::uint64_t cut = m_landing->size;
    if (!cut || !m_card) {
        const auto entries = std::exchange(m_cutting, {});
        m_answering.reset();
        if (!entries.empty() && !std::exchange(m_told, true) && m_log) m_log(L"windows: the graphics card did not finish a picture");
        return false;
    }
    ID3D11DeviceContext& context = *m_card->context.Get();
    // One window alone: what has changed on the display is most likely in it.
    std::vector<UINT> asked;
    if (m_cutting.size() > 1)
        for (UINT i = 0; i < std::min(static_cast<UINT>(m_cutting.size()), kMost); ++i)
            if (const Entry& entry = m_cutting[i];
                !entry.changed && entry.surface->known && entry.surface->width == entry.look.width && entry.surface->height == entry.look.height)
                asked.push_back(i);
    for (UINT i = 0; i < m_cutting.size(); ++i) m_cutting[i].changed = !std::ranges::contains(asked, i);
    if (asked.empty()) return Show(false);
    constexpr UINT kNone[4]{};
    context.ClearUnorderedAccessViewUint(m_card->differing.Get(), kNone);
    context.CSSetShader(m_card->differ.Get(), nullptr, 0);
    context.CSSetConstantBuffers(0, 1, m_card->constants.GetAddressOf());
    context.CSSetUnorderedAccessViews(0, 1, m_card->differing.GetAddressOf(), nullptr);
    for (const UINT i : asked) {
        const Look& look = m_cutting[i].look;
        const Surface& surface = *m_cutting[i].surface;
        const Constants constants{
            .width = look.width, .height = look.height, .kind = 0, .index = i, .across = 0, .down = 0, .margin = 0, .radius = 0, .ink = {}, .paper = {}};
        context.UpdateSubresource(m_card->constants.Get(), 0, nullptr, &constants, 0, 0);
        ID3D11ShaderResourceView* const views[]{surface.cuts[surface.next].view.Get(), surface.cuts[1 - surface.next].view.Get()};
        context.CSSetShaderResources(0, static_cast<UINT>(std::size(views)), views);
        context.Dispatch((look.width + 7) / 8, (look.height + 7) / 8, 1);
    }
    ID3D11ShaderResourceView* const nothing[2]{};
    ID3D11UnorderedAccessView* const nowhere = nullptr;
    context.CSSetShaderResources(0, static_cast<UINT>(std::size(nothing)), nothing);
    context.CSSetUnorderedAccessViews(0, 1, &nowhere, nullptr);
    context.CopyResource(m_card->answers.Get(), m_card->differs.Get());
    if (const HRESULT hr = m_card->After(m_compared.get()); FAILED(hr)) return Failed(hr);
    return true;
}

bool Pictures::Show(bool compared) {
    if (!m_card) return false;
    ID3D11DeviceContext& context = *m_card->context.Get();
    auto entries = std::exchange(m_cutting, {});
    if (compared) {
        D3D11_MAPPED_SUBRESOURCE answers{};
        if (const HRESULT hr = context.Map(m_card->answers.Get(), 0, D3D11_MAP_READ, 0, &answers); FAILED(hr)) return Failed(hr);
        for (std::size_t i = 0; i < std::min<std::size_t>(entries.size(), kMost); ++i) entries[i].changed |= static_cast<const UINT*>(answers.pData)[i] != 0;
        context.Unmap(m_card->answers.Get(), 0);
    }
    HRESULT hr = S_OK;
    bool drawn = false;
    for (const Entry& entry : entries) {
        if (!entry.changed) continue;
        hr = Draw(entry.look, *entry.surface);
        if (SUCCEEDED(hr)) hr = Shade(entry.look, *entry.surface);
        if (FAILED(hr)) return Failed(hr);
        drawn = true;
    }
    if (m_answering && FAILED(hr = Deliver())) return Failed(hr);
    if (!drawn) return false;
    hr = m_card->After(m_drawn.get());
    return SUCCEEDED(hr) || Failed(hr);
}

HRESULT Pictures::Draw(const Look& look, Surface& surface) const {
    ID3D11DeviceContext& context = *m_card->context.Get();
    HRESULT hr = S_OK;
    if (surface.width != look.width || surface.height != look.height) {
        context.Flush();  // it lets go of the old buffers
        hr = surface.chain->ResizeBuffers(0, look.width, look.height, DXGI_FORMAT_UNKNOWN, 0);
        if (FAILED(hr)) return hr;
        surface.width = look.width;
        surface.height = look.height;
    }
    D2D1_SIZE_F scale{1, 1};
    if (RECT all; look.stretched && GetClientRect(look.window, &all) && all.right && all.bottom)
        scale = {static_cast<float>(all.right) / static_cast<float>(look.width), static_cast<float>(all.bottom) / static_cast<float>(look.height)};
    if (scale.width != surface.scale.width || scale.height != surface.scale.height) {
        hr = surface.visual->SetTransform(D2D1::Matrix3x2F::Scale(scale));
        if (SUCCEEDED(hr)) hr = m_card->composition->Commit();
        if (FAILED(hr)) return hr;
        surface.scale = scale;
    }
    ComPtr<ID3D11Texture2D> back;
    ComPtr<ID3D11RenderTargetView> onto;
    hr = surface.chain->GetBuffer(0, IID_PPV_ARGS(&back));
    if (SUCCEEDED(hr)) hr = m_card->device->CreateRenderTargetView(back.Get(), nullptr, &onto);
    if (FAILED(hr)) return hr;
    const Frame* const frame = look.frame.get();
    const Constants constants{
        .width = look.width,
        .height = look.height,
        .kind = static_cast<UINT>(look.kind),
        .index = 0,
        .across = frame ? frame->across : 0,
        .down = frame ? frame->down : 0,
        .margin = frame ? frame->margin : 0,
        .radius = static_cast<float>(look.height) / 2,
        .ink = Float(look.ink),
        .paper = Float(look.paper)};
    context.UpdateSubresource(m_card->constants.Get(), 0, nullptr, &constants, 0, 0);
    const CD3D11_VIEWPORT all(0.0f, 0.0f, static_cast<float>(look.width), static_cast<float>(look.height));
    ID3D11ShaderResourceView* const views[]{surface.cuts[surface.next].view.Get(), surface.edge.Get()};
    context.OMSetRenderTargets(1, onto.GetAddressOf(), nullptr);
    context.RSSetViewports(1, &all);
    context.IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context.VSSetShader(m_card->whole.Get(), nullptr, 0);
    context.PSSetShader(m_card->paint.Get(), nullptr, 0);
    context.PSSetConstantBuffers(0, 1, m_card->constants.GetAddressOf());
    context.PSSetShaderResources(0, static_cast<UINT>(std::size(views)), views);
    context.Draw(3, 0);
    context.OMSetRenderTargets(0, nullptr, nullptr);
    ID3D11ShaderResourceView* const nothing[2]{};
    context.PSSetShaderResources(0, static_cast<UINT>(std::size(nothing)), nothing);
    hr = surface.chain->Present(0, 0);
    if (FAILED(hr)) return hr;
    surface.next = 1 - surface.next;
    surface.known = true;
    return S_OK;
}

// What lies around the window, in a window of its own: four corners, and between them a row or a column of pixels stretched to
// the length of the edge. A new size moves these pieces and draws nothing.
HRESULT Pictures::Shade(const Look& look, Surface& surface) const {
    if (!look.shade || !look.frame || !look.frame->margin || !IsWindow(look.shade)) return S_OK;
    if (surface.shadeFrame == look.frame && surface.shadeWidth == look.width && surface.shadeHeight == look.height) return S_OK;
    IDCompositionDevice& composition = *m_card->composition.Get();
    HRESULT hr = S_OK;
    if (!surface.around) {
        hr = composition.CreateTargetForHwnd(look.shade, TRUE, &surface.around);
        if (SUCCEEDED(hr)) hr = composition.CreateVisual(&surface.shade);
        for (ComPtr<IDCompositionVisual>& piece : surface.pieces) {
            if (SUCCEEDED(hr)) hr = composition.CreateVisual(&piece);
            if (SUCCEEDED(hr)) hr = piece->SetBitmapInterpolationMode(DCOMPOSITION_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
            if (SUCCEEDED(hr)) hr = surface.shade->AddVisual(piece.Get(), FALSE, nullptr);
        }
        if (SUCCEEDED(hr)) hr = surface.around->SetRoot(surface.shade.Get());
        if (FAILED(hr)) {
            surface.around.Reset();
            return hr;
        }
    }
    const Frame& frame = *look.frame;
    const UINT margin = frame.margin, half = margin + frame.across, upper = margin + frame.down, row = 2 * half, rows = 2 * upper;
    struct Piece {
        UINT x, y, width, height;  // in the frame
        float left, top, wide = 1, high = 1;
    };
    const float right = static_cast<float>(look.width + 2 * margin), below = static_cast<float>(look.height + 2 * margin), h = static_cast<float>(half),
                v = static_cast<float>(upper), m = static_cast<float>(margin);
    const Piece pieces[]{{0, 0, half, upper, 0, 0},
                         {half, 0, half, upper, right - h, 0},
                         {0, upper, half, upper, 0, below - v},
                         {half, upper, half, upper, right - h, below - v},
                         {half - 1, 0, 1, margin, h, 0, right - 2 * h, 1},
                         {half - 1, rows - margin, 1, margin, h, below - m, right - 2 * h, 1},
                         {0, upper - 1, margin, 1, 0, v, 1, below - 2 * v},
                         {row - margin, upper - 1, margin, 1, right - m, v, 1, below - 2 * v}};
    for (std::size_t i = 0; i < std::size(pieces) && SUCCEEDED(hr); ++i) {
        const Piece& piece = pieces[i];
        IDCompositionVisual& visual = *surface.pieces[i].Get();
        const bool there = piece.wide > 0 && piece.high > 0;
        if (!there) {
            hr = visual.SetContent(nullptr);
        } else if (
            surface.shadeFrame != look.frame || !surface.shadeWidth || (i > 3 && (right > 2 * h) != (surface.shadeWidth + 2 * margin > 2 * half)) ||
            (i > 3 && (below > 2 * v) != (surface.shadeHeight + 2 * margin > 2 * upper))) {
            std::vector<std::uint32_t> pixels(std::size_t{piece.width} * piece.height);
            for (UINT y = 0; y < piece.height; ++y)
                for (UINT x = 0; x < piece.width; ++x) {
                    const UINT i2 = piece.x + x, j2 = piece.y + y;
                    const bool inside = i2 >= margin && i2 < row - margin && j2 >= margin && j2 < rows - margin;  // that is the window itself
                    pixels[std::size_t{y} * piece.width + x] = inside ? 0 : frame.pixels[std::size_t{j2} * row + i2];
                }
            ComPtr<IDCompositionSurface> sheet;
            ComPtr<ID3D11Texture2D> texture;
            POINT at{};
            hr = composition.CreateSurface(piece.width, piece.height, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED, &sheet);
            if (SUCCEEDED(hr)) hr = sheet->BeginDraw(nullptr, IID_PPV_ARGS(&texture), &at);
            if (SUCCEEDED(hr)) {
                const D3D11_BOX box{static_cast<UINT>(at.x), static_cast<UINT>(at.y), 0, at.x + piece.width, at.y + piece.height, 1};
                m_card->context->UpdateSubresource(texture.Get(), 0, &box, pixels.data(), piece.width * 4, 0);
                hr = sheet->EndDraw();
            }
            if (SUCCEEDED(hr)) hr = visual.SetContent(sheet.Get());
        }
        if (SUCCEEDED(hr)) hr = visual.SetOffsetX(piece.left);
        if (SUCCEEDED(hr)) hr = visual.SetOffsetY(piece.top);
        if (SUCCEEDED(hr) && i < 4) {  // in a window smaller than two corners each has its half
            const float across = std::min(h, std::ceil(right / 2)), down = std::min(v, std::ceil(below / 2));
            hr = visual.SetClip(
                D2D1::RectF(i % 2 ? h - std::min(h, right - across) : 0, i / 2 ? v - std::min(v, below - down) : 0, i % 2 ? h : across, i / 2 ? v : down));
        }
        if (SUCCEEDED(hr) && there) hr = visual.SetTransform(D2D1::Matrix3x2F::Scale(piece.wide, piece.high));
    }
    if (SUCCEEDED(hr)) hr = composition.Commit();
    if (FAILED(hr)) return hr;
    surface.shadeFrame = look.frame;
    surface.shadeWidth = look.width;
    surface.shadeHeight = look.height;
    return S_OK;
}

// The part of the display that somebody wants to read.
HRESULT Pictures::Deliver() {
    const Request request = std::move(*std::exchange(m_answering, std::nullopt));
    Image image{
        .width = static_cast<std::uint32_t>(request.part.right - request.part.left),
        .height = static_cast<std::uint32_t>(request.part.bottom - request.part.top),
        .pixels = {},
        .serial = m_cutSerial};
    const CD3D11_TEXTURE2D_DESC kind(DXGI_FORMAT_B8G8R8A8_UNORM, image.width, image.height, 1, 1, 0, D3D11_USAGE_STAGING, D3D11_CPU_ACCESS_READ);
    ComPtr<ID3D11Texture2D> readable;
    HRESULT hr = m_card->device->CreateTexture2D(&kind, nullptr, &readable);
    if (FAILED(hr)) return hr;
    const D3D11_BOX part{0, 0, 0, image.width, image.height, 1};
    m_card->context->CopySubresourceRegion(readable.Get(), 0, 0, 0, 0, m_reading->cuts[0].texture.Get(), 0, &part);
    D3D11_MAPPED_SUBRESOURCE rows{};
    if (FAILED(hr = m_card->context->Map(readable.Get(), 0, D3D11_MAP_READ, 0, &rows))) return hr;
    image.pixels.resize(std::size_t{image.width} * image.height);
    for (std::uint32_t y = 0; y < image.height; ++y)
        std::memcpy(
            &image.pixels[std::size_t{y} * image.width], static_cast<const std::uint8_t*>(rows.pData) + std::size_t{y} * rows.RowPitch,
            std::size_t{image.width} * 4);
    m_card->context->Unmap(readable.Get(), 0);
    request.done(std::move(image));
    return S_OK;
}

// The card was reset or its driver replaced: everything anew at the next picture.
bool Pictures::Failed(HRESULT hr) {
    if (m_log) m_log(ErrorText(L"windows: Direct3D 11", static_cast<unsigned long>(hr)));
    m_cutting.clear();
    m_answering.reset();
    m_reading.reset();
    const std::scoped_lock guard(m_lock);
    for (auto& [id, entry] : m_entries) {
        entry.surface.reset();
        entry.changed = true;
    }
    m_card.reset();
    return false;
}

}  // namespace WM::Windows
