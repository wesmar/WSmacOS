// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "gpu/GraphicsDevice.h"
#include "support/Config.h"
#include "support/Text.h"
#include <algorithm>
#include <ranges>
#include <span>
#include <string>

#pragma comment(lib, "dxgi.lib")

namespace WM::Gpu {
namespace {

constexpr UINT64 kRegion = 1ull << 30;
constexpr UINT64 kSecond = 256ull << 20;  // the memory of the second display, behind the region in its section
constexpr UINT64 kPageSize = 4096;
// The library calls it BAR4. Hyper-V takes a doorbell back only when the number of its BAR is also the place of the
// BAR among those the device has (vmvpci.dll of Windows 11 build 26300 looks for ranges.at(BAR)); with BAR4 it fails,
// the old doorbell stays, and the first command of the next queue at that place wakes nobody.
constexpr HDV_PCI_BAR_SELECTOR kDoorbells = HDV_PCI_BAR1;
constexpr UINT64 kDoorbellsSize = 4ull << 20;
constexpr std::uint64_t kQuiesceMs = 5000;

using ReservedMemory = Unique<traits::NullIsInvalid<void*, [](void* place) { VirtualFree(place, 0, MEM_RELEASE); }>>;

constexpr Pci::Identity kIdentity{
    .emulator = {0x7d6f3c52, 0x5247, 0x4b1e, {0x9a, 0x31, 0x57, 0x53, 0x6d, 0x61, 0x63, 0x01}},
    .instance = {0x7d6f3c52, 0x5247, 0x4b1e, {0x9a, 0x31, 0x57, 0x53, 0x6d, 0x61, 0x63, 0x02}},
    .ids =
        {.VendorID = 0x1234,
         .DeviceID = 0x5247,
         .RevisionID = 1,
         .ProgIf = 0,
         .SubClass = 0x80,
         .BaseClass = 0x03,
         .SubVendorID = 0x1234,
         .SubSystemID = 0x5247},
    // Registers 4 KiB; doorbells 4 MiB; region 1 GiB, 64-bit, prefetchable (two BARs); second display 256 MiB, prefetchable.
    .bars = {
        0xFFFFF000u, static_cast<UINT32>(~(kDoorbellsSize - 1)), static_cast<UINT32>(~(kRegion - 1)) | 0xC, 0xFFFFFFFFu, 0,
        static_cast<UINT32>(~(kSecond - 1)) | 0x8}};

}  // namespace

GraphicsDevice::GraphicsDevice(const Library& library) : Device(kIdentity), m_library(library) {}

void GraphicsDevice::Prepare(const Pci::GuestMemory& memory) {
    if (m_device || m_preparing.valid()) return;
    m_preparing = std::async(std::launch::async, [this, &memory]() -> Result<> {
        SetThreadDescription(GetCurrentThread(), L"WSmacOS card");
        // The library reads nothing before macOS speaks to it, but it wants addresses. Started gives it the true ones.
        std::vector<ReservedMemory> places;
        std::vector<RvgMemoryRange> ranges;
        for (const auto& range : memory.ranges()) {
            places.emplace_back(VirtualAlloc(nullptr, range.size, MEM_RESERVE, PAGE_NOACCESS));
            if (!places.back()) return {};  // Started makes it
            ranges.push_back({range.address, range.size, places.back().get()});
        }
        const RvgMemoryMap map{ranges.data(), ranges.size()};
        m_early = true;
        return Create(&map);
    });
}

Result<> GraphicsDevice::Prepared() { return m_preparing.valid() ? m_preparing.get() : Result<>(); }

Result<> GraphicsDevice::Started() {
    if (auto prepared = Prepared(); !prepared) return prepared;
    std::vector<RvgMemoryRange> ranges;
    if (guest().open())
        for (const auto& range : guest().ranges()) ranges.push_back({range.address, range.size, range.at});
    const RvgMemoryMap memory{ranges.data(), ranges.size()};
    // Made for a machine that did not start; this one keeps its memory to itself. Not Release: after that the library works no more.
    if (std::exchange(m_early, false) && !guest().open()) m_library.release(std::exchange(m_device, nullptr));
    if (!m_device) return Create(guest().open() ? &memory : nullptr);
    if (!m_reads) return {};
    if (!guest().open()) return Fail(ErrorText(Text::Get(IDS_ERR_GUEST_MEMORY), static_cast<unsigned long>(guest().error())));
    if (const RvgStatus status = m_library.moveMemory(m_device, &memory); status != RVG_OK)
        return Fail(Text::Format(IDS_ERR_GRAPHICS, FromUtf8(m_library.message(status))));
    return {};
}

Result<> GraphicsDevice::Create(const RvgMemoryMap* memory) {
    RvgGraphicsCallbacks callbacks{};
    callbacks.struct_size = sizeof callbacks;
    callbacks.ctx = this;
    callbacks.raise_interrupt = [](void* context, uint32_t) {
        auto& self = *static_cast<GraphicsDevice*>(context);
        if (self.m_abandoned) return;
        ++self.m_raised;
        self.Interrupt();
    };
    callbacks.route_doorbell = [](void* context, uint64_t route, uint32_t ring, int32_t bell) {
        return static_cast<GraphicsDevice*>(context)->Route(route, HDV_PCI_BAR0, RVG_GRAPHICS_REG_DOORBELL, ring, bell);
    };
    callbacks.route_doorbell_page = [](void* context, uint64_t route, uint32_t page, uint32_t ring, int32_t bell) {
        return static_cast<GraphicsDevice*>(context)->Route(route, kDoorbells, static_cast<UINT64>(page) * RVG_GRAPHICS_DOORBELL_PAGE_SIZE, ring, bell);
    };
    callbacks.scanout_written = [](void* context, uint32_t, uint32_t bar, uint64_t offset, uint64_t length) {
        static_cast<GraphicsDevice*>(context)->Look(bar, offset, length);
        return true;  // we do not know, so it draws at each refresh
    };

    callbacks.cursor_glyph = [](void* context, uint32_t display, const RvgCursorGlyph* glyph) {
        if (const auto& self = *static_cast<GraphicsDevice*>(context); self.m_options.cursor && !self.m_abandoned && display == kSecondDisplay)
            self.m_options.cursor(*glyph);
    };
    callbacks.cursor_show = [](void* context, uint32_t display, uint8_t show) {
        if (const auto& self = *static_cast<GraphicsDevice*>(context); self.m_options.cursorShown && !self.m_abandoned && display == kSecondDisplay)
            self.m_options.cursorShown(show != 0);
    };

    RvgWindowCallbacks hands{};
    hands.struct_size = sizeof hands;
    hands.ctx = this;
    // The library itself sends only the wheel, and the motion for games that hide the pointer.
    hands.pointer = [](void* context, uint16_t x, uint16_t y, uint16_t width, uint16_t height, uint32_t buttons) {
        if (const auto& self = *static_cast<GraphicsDevice*>(context); self.m_options.pointer && !self.m_abandoned)
            self.m_options.pointer(x, y, width, height, buttons);
    };
    hands.key = [](void* context, uint16_t usage, bool down) {
        if (const auto& self = *static_cast<GraphicsDevice*>(context); self.m_options.key && !self.m_abandoned) self.m_options.key(usage, down);
    };
    hands.close = [](void* context) {
        if (const auto& self = *static_cast<GraphicsDevice*>(context); self.m_options.closed && !self.m_abandoned) self.m_options.closed();
    };
    RvgWindowConfig window{};
    window.struct_size = sizeof window;
    window.callbacks = &hands;
    window.mode_width = m_options.width;
    window.mode_height = m_options.height;
    window.ratio_width = 16;
    window.ratio_height = 9;

    RvgGraphicsDeviceConfig config{};
    config.struct_size = sizeof config;
    config.callbacks = &callbacks;
    config.guest_arch = RVG_GUEST_ARCH_X86_64;
    config.doorbell_pages = 1;
    config.memory_map = memory;
    // The second display is never seen as a whole: the windows of single programs lie on it (windows/WindowDesk.h).
    const RvgDisplayCoord modes[]{{m_options.width, m_options.height}, {kSecondWidth, kSecondHeight}};
    config.display_count = static_cast<std::uint32_t>(std::size(modes));
    config.connected_displays = 1;  // only the first one, at first
    config.headless_modes = modes;
    if (m_options.window) config.window = &window;
    // The library's warnings, each kind once, and what it found out about the card and the films it decodes: some lines at a start
    // for a report.
    SetEnvironmentVariableW(L"REIMS_VGPU_LOG_DEFAULT", L"warn,reims_vgpu_vulkan::rt_platform=info,reims_vgpu::graphics::dxva=info");
    SetEnvironmentVariableW(L"REIMS_VGPU_COMPILE_COMMAND", kCompileCommand);  // without it macOS gets an error for its heaviest shaders
    SetEnvironmentVariableW(L"REIMS_VGPU_WINDOW_TITLE", Config::kAppTitle);  // read once by the library: our name and our icon on its window

    if (const RvgStatus status = m_library.create(&config, &m_device); status != RVG_OK)
        return Fail(Text::Format(IDS_ERR_GRAPHICS, FromUtf8(m_library.message(status))));
    std::uint64_t size = 0;
    const void* const region = m_library.region(m_device, &size);
    if (!region || size != kRegion || !m_library.section(m_device)) return Fail(Text::Format(IDS_ERR_GRAPHICS, Text::Get(IDS_ERR_REGION)));
    m_region = static_cast<const std::uint8_t*>(region);
    m_reads = memory != nullptr;
    // Without the event the writes come to us as before.
    if (KernelHandle control{CreateEventW(nullptr, TRUE, FALSE, nullptr)}; control && m_library.listen(m_device, control.get()) == RVG_OK)
        m_controlBell = std::move(control);
    return {};
}

bool GraphicsDevice::Release() {
    (void)Prepared();
    if (!m_device) return true;
    m_dark = false;  // a last look at the display may be under way and has nobody to tell
    m_library.release(std::exchange(m_device, nullptr));
    return m_library.quiesce(kQuiesceMs);
}

void GraphicsDevice::Abandon() {
    m_abandoned = true;
    m_dark = false;
    m_device = nullptr;
}

UINT32 GraphicsDevice::ReadRegister(UINT64 offset, bool) { return m_library.read(m_device, offset); }

void GraphicsDevice::WriteRegister(UINT64 offset, UINT32 value) {
    m_library.write(m_device, offset, value);
    if (offset != RVG_GRAPHICS_REG_DOORBELL) MapSecond();
}

// Before the write of the guest that takes the display is over, for it uses the memory right after that.
void GraphicsDevice::MapSecond() {
    if ((m_mapped && m_library.secondOpen(m_device)) == m_second) return;
    const std::scoped_lock guard(m_seconding);
    const bool open = m_mapped && m_library.secondOpen(m_device);
    if (open == m_second) return;
    if (open)
        m_second = Took(
            HdvCreateSectionBackedMmioRange(
                handle(), HDV_PCI_BAR5, 0, kSecond / kPageSize, HdvMmioMappingFlagWriteable, m_library.section(m_device), kRegion / kPageSize),
            L"the second display");
    else {
        HdvDestroySectionBackedMmioRange(handle(), HDV_PCI_BAR5, 0);
        m_second = false;
    }
}

bool GraphicsDevice::ConnectSecond(bool connected) { return m_device && m_library.plug(m_device, kSecondDisplay, connected) == RVG_OK; }

void GraphicsDevice::WatchSecond(HANDLE shown) {
    if (m_device) (void)m_library.watch(m_device, kSecondDisplay, shown ? [](void* context, std::uint32_t) { SetEvent(context); } : RvgDisplayShownFn{}, shown);
}

Result<RvgCutTarget*> GraphicsDevice::MakeTarget(HANDLE texture, std::uint32_t width, std::uint32_t height, std::uint32_t bindings) {
    RvgCutTarget* target = nullptr;
    if (const RvgStatus status = m_library.target(m_device, texture, width, height, bindings, &target); status != RVG_OK)
        return Fail(Text::Format(IDS_ERR_GRAPHICS, FromUtf8(m_library.message(status))));
    return target;
}

bool GraphicsDevice::CutSecond(std::span<const RvgCut> cuts, RvgCutDoneFn done, void* context) {
    return m_device && m_library.cut(m_device, kSecondDisplay, cuts.data(), static_cast<std::uint32_t>(cuts.size()), done, context) == RVG_OK;
}

// The one with the numbers that the library names for the card it draws on. Nullptr: not found.
Microsoft::WRL::ComPtr<IDXGIAdapter> GraphicsDevice::Adapter() const {
    std::string text(std::size_t{1} << 16, '\0');
    text.resize(std::min(text.size(), m_library.cards(text.data(), text.size())));
    unsigned vendor = 0, card = 0;
    for (const auto part : std::views::split(std::string_view(text), '\n'))
        if (const std::string line{std::string_view(part)}; line.starts_with('*') && sscanf_s(line.c_str(), "*\t%x:%x", &vendor, &card) == 2) break;
    Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
    Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return nullptr;
    for (UINT i = 0; SUCCEEDED(factory->EnumAdapters(i, adapter.ReleaseAndGetAddressOf())); ++i)
        if (DXGI_ADAPTER_DESC facts{}; SUCCEEDED(adapter->GetDesc(&facts)) && facts.VendorId == vendor && facts.DeviceId == card) return adapter;
    return nullptr;
}

void GraphicsDevice::WriteBar(HDV_PCI_BAR_SELECTOR bar, UINT64 offset, UINT32 value) {
    if (bar == kDoorbells) m_library.ring(m_device, offset, value);
}

bool GraphicsDevice::Route(std::uint64_t route, HDV_PCI_BAR_SELECTOR bar, UINT64 offset, UINT32 value, std::int32_t bell) {
    const std::scoped_lock guard(m_routing);
    const Doorbell doorbell{bar, offset, value};
    if (const auto known = m_routes.find(doorbell); known != m_routes.end()) {
        if (bell == -1 && known->second != route) return false;  // another queue has it by now
        (void)HdvUnregisterDoorbell(handle(), bar, offset, value, HDV_DOORBELL_FLAG_TRIGGER_SIZE_DWORD);
        m_routes.erase(known);
    }
    if (bell == -1 || !m_mapped) return false;
    if (!m_forgets) m_forgets = Forgets();
    if (!*m_forgets) return false;
    // The handles of Windows have 32 significant bits.
    if (!Took(HdvRegisterDoorbell(handle(), bar, offset, value, HDV_DOORBELL_FLAG_TRIGGER_SIZE_DWORD, LongToHandle(bell)), L"the doorbell of a queue"))
        return false;
    m_routes.emplace(doorbell, route);
    return true;
}

bool GraphicsDevice::Forgets() {
    constexpr UINT64 kLastPage = kDoorbellsSize - RVG_GRAPHICS_DOORBELL_PAGE_SIZE;
    const KernelHandle event{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    return event &&
           Took(
               HdvRegisterDoorbell(handle(), kDoorbells, kLastPage, RVG_GRAPHICS_DOORBELL_CONTROL, HDV_DOORBELL_FLAG_TRIGGER_SIZE_DWORD, event.get()),
               L"doorbells for queues") &&
           Took(
               HdvUnregisterDoorbell(handle(), kDoorbells, kLastPage, RVG_GRAPHICS_DOORBELL_CONTROL, HDV_DOORBELL_FLAG_TRIGGER_SIZE_DWORD),
               L"doorbells for queues, which stay");
}

void GraphicsDevice::DropRoutes() {
    const std::scoped_lock guard(m_routing);
    for (const auto& [doorbell, route] : m_routes)
        (void)HdvUnregisterDoorbell(handle(), std::get<0>(doorbell), std::get<1>(doorbell), std::get<2>(doorbell), HDV_DOORBELL_FLAG_TRIGGER_SIZE_DWORD);
    m_routes.clear();
}

void GraphicsDevice::ListenToControl() {
    if (m_controlBell)
        (void)Took(
            HdvRegisterDoorbell(
                handle(), HDV_PCI_BAR0, RVG_GRAPHICS_REG_DOORBELL, RVG_GRAPHICS_DOORBELL_CONTROL, HDV_DOORBELL_FLAG_TRIGGER_SIZE_DWORD, m_controlBell.get()),
            L"the doorbell of the control queue");
}

void GraphicsDevice::MemoryChanged(bool on) {
    if (on && !m_mapped) {
        m_mapped = Took(
            HdvCreateSectionBackedMmioRange(handle(), HDV_PCI_BAR2, 0, kRegion / kPageSize, HdvMmioMappingFlagWriteable, m_library.section(m_device), 0),
            L"shared memory");
        if (m_mapped) {
            ListenToControl();
            MapSecond();
        }
    } else if (!on && m_mapped.exchange(false)) {
        DropRoutes();
        if (m_controlBell)
            (void)HdvUnregisterDoorbell(handle(), HDV_PCI_BAR0, RVG_GRAPHICS_REG_DOORBELL, RVG_GRAPHICS_DOORBELL_CONTROL, HDV_DOORBELL_FLAG_TRIGGER_SIZE_DWORD);
        // The machine's worker process dies when a mapping outlives the memory decoding.
        HdvDestroySectionBackedMmioRange(handle(), HDV_PCI_BAR2, 0);
        MapSecond();
    }
}

void GraphicsDevice::Detached() {
    (void)Prepared();
    if (m_device) m_library.reset(m_device);  // waits for the card: nothing of its work writes to the guest any more
}

// Black until something stands in the middle of the display, or a program of macOS gives a picture of its own.
void GraphicsDevice::Look(std::uint32_t bar, std::uint64_t offset, std::uint64_t length) {
    if (!m_dark) return;
    if (length) {
        const std::uint8_t* const region = m_region;
        if (bar != RVG_GRAPHICS_PCI_BAR_REGION || !region || offset > kRegion || length > kRegion - offset) return;
        const std::span rows(reinterpret_cast<const std::uint32_t*>(region + offset), length / sizeof(std::uint32_t));
        const std::span middle = rows.subspan(rows.size() / 20 * 9, rows.size() / 10);
        if (std::ranges::none_of(middle, [](std::uint32_t pixel) { return pixel & 0xFFFFFF; })) return;
    }
    if (m_dark.exchange(false) && m_options.pictured) m_options.pictured();
}

// The mapping and the doorbells went with the machine.
void GraphicsDevice::Reset() {
    m_dark = true;
    m_mapped = m_second = false;
    const std::scoped_lock guard(m_routing);
    m_routes.clear();
}

Result<> GraphicsDevice::SaveFrame(const std::wstring& path) {
    std::uint64_t count = 0;
    RvgDisplayFrame* frame = nullptr;
    std::uint8_t* pixels = nullptr;
    std::uint32_t width = 0, height = 0;
    if (const RvgStatus status = m_library.frame(m_device, 0, &count, &frame, &pixels, &width, &height); status != RVG_OK || !pixels)
        return Fail(Text::Format(IDS_ERR_GRAPHICS, FromUtf8(m_library.message(status))));

    const DWORD bytes = width * height * 4;
    constexpr DWORD kHeaders = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);
    BITMAPFILEHEADER file{};
    file.bfType = 0x4D42;
    file.bfSize = kHeaders + bytes;
    file.bfOffBits = kHeaders;
    BITMAPINFOHEADER info{};
    info.biSize = sizeof info;
    info.biWidth = static_cast<LONG>(width);
    info.biHeight = -static_cast<LONG>(height);  // top row first
    info.biPlanes = 1;
    info.biBitCount = 32;

    const FileHandle out(CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    DWORD written = 0;
    const bool saved = out && WriteFile(out.get(), &file, sizeof file, &written, nullptr) && WriteFile(out.get(), &info, sizeof info, &written, nullptr) &&
                       WriteFile(out.get(), pixels, bytes, &written, nullptr) && written == bytes;
    const DWORD error = GetLastError();
    m_library.releaseFrame(frame);
    if (!saved) return Fail(ErrorText(path, error));
    return {};
}

}  // namespace WM::Gpu
