// WSmacOS © 2026 Marek Wesołowski - wesmar
// The display and Metal device: PCI 1234:5247. BAR0 registers and BAR1 doorbells go to the library,
// BAR2 is 1 GiB of memory shared by the guest and the library.
#pragma once
#include "gpu/Library.h"
#include "pci/Device.h"
#include "support/Handle.h"
#include <functional>
#include <future>
#include <map>
#include <mutex>
#include <optional>
#include <tuple>

namespace WM::Gpu {

struct Options {
    bool window = true;  // the library's own window; without one there is only the picture in memory
    std::uint16_t width = 1920, height = 1080;
    std::function<void(std::uint16_t usage, bool down)> key;  // from the window's thread
    // From the window's thread too: the pixel of the pointer, the size of the picture, the buttons held.
    std::function<void(std::uint16_t x, std::uint16_t y, std::uint16_t width, std::uint16_t height, std::uint32_t buttons)> pointer;
    std::function<void()> closed;                             // the person closed the window
    std::function<void()> pictured;  // the first picture after a start, from the thread that draws the window
};

class GraphicsDevice final : public Pci::Device {
public:
    explicit GraphicsDevice(const Library& library);
    ~GraphicsDevice() override { Release(); }

    void Set(Options options) { m_options = std::move(options); }  // before the machine starts
    // Opens the card on a thread of its own: that takes about as long as Windows needs for the machine, whose start waits
    // for it at the end. Only for a machine that must give us `memory`, and only once the host has taken all devices:
    // before that nobody else may touch COM (vmm/Machine.cpp).
    void Prepare(const Pci::GuestMemory& memory);
    // After the host is torn down. False: the library still has work running, end the process at once.
    bool Release();
    // What the library has done so far, into the log. Asked twice, 2 to 60 s apart, it adds what held the picture back in between:
    // the card, macOS or us.
    void WriteCounts() const { m_library.counts(); }
    // The picture on the display as a BMP file.
    Result<> SaveFrame(const std::wstring& path);

    [[nodiscard]] std::uint64_t raised() const noexcept { return m_raised; }

private:
    UINT32 ReadRegister(UINT64 offset, bool whole) override;
    void WriteRegister(UINT64 offset, UINT32 value) override;
    void WriteBar(HDV_PCI_BAR_SELECTOR bar, UINT64 offset, UINT32 value) override;
    void MemoryChanged(bool on) override;
    // The library's device is made with the first machine and stays for the next ones.
    Result<> Started() override;
    void Detached() override;
    void Reset() override;

    Result<> Create(const RvgMemoryMap* memory);
    Result<> Prepared();  // waits until the card is open
    // Each queue of commands has a doorbell: a place and the value written there. As a write that comes to us it
    // stops the CPU of the guest for as long as it takes to wake us; Hyper-V sets the event of the queue by itself.
    // Without an event the route goes.
    bool Route(std::uint64_t route, HDV_PCI_BAR_SELECTOR bar, UINT64 offset, UINT32 value, std::int32_t bell);
    void DropRoutes();
    // Whether Hyper-V takes a doorbell back, tried with one nobody rings: the control queue has no place in the pages.
    // Where it does not, no queue gets one: a doorbell that stays swallows the first command of a later queue.
    bool Forgets();
    // The library asks before it draws what the guest wrote into the memory of the display, and says when that is over.
    void Look(std::uint32_t bar, std::uint64_t offset, std::uint64_t length);
    // The control queue has one event for the life of the library's device; the library waits for it.
    void ListenToControl();

    const Library m_library;
    Options m_options;
    RvgGraphicsDevice* m_device = nullptr;
    // Mapped until the last of the library's threads has ended, which may be after its device was released. So a thread
    // of the library asks this, not the device.
    std::atomic<const std::uint8_t*> m_region = nullptr;
    std::atomic<bool> m_dark = true;  // no picture since the start
    bool m_reads = false;  // it knows the memory of the guest
    bool m_early = false;  // it was made before there was any, and no machine has used it
    std::atomic<bool> m_mapped = false;
    using Doorbell = std::tuple<HDV_PCI_BAR_SELECTOR, UINT64, UINT32>;
    KernelHandle m_controlBell;
    std::mutex m_routing;
    std::map<Doorbell, std::uint64_t> m_routes;  // the route that has each one now
    std::optional<bool> m_forgets;
    std::atomic<std::uint64_t> m_raised = 0;
    std::future<Result<>> m_preparing;
};

}  // namespace WM::Gpu
