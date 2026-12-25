// WSmacOS © 2026 Marek Wesołowski - wesmar
// The Metal to Vulkan library (reims-vgpu, LGPL-3.0-or-later), loaded at run time from its own DLL.
#pragma once
#include "support/Common.h"
#include <Windows.h>
#pragma warning(push, 0)
#include <reims_vgpu.h>
#pragma warning(pop)

// Ours, added to the library: the section behind the device's shared region. Hyper-V maps sections
// into a machine, not pointers. The handle belongs to the device.
extern "C" void* rvg_graphics_device_region_section(const RvgGraphicsDevice* device);
// Ours too: the memory of the guest lies at other addresses, because its machine is a new one.
extern "C" RvgStatus rvg_graphics_device_move_memory(RvgGraphicsDevice* device, const RvgMemoryMap* map);

namespace WM::Gpu {

struct Library {
    decltype(&rvg_graphics_device_create) create = nullptr;
    decltype(&rvg_graphics_device_release) release = nullptr;
    decltype(&rvg_graphics_device_reset) reset = nullptr;
    decltype(&rvg_graphics_device_region) region = nullptr;
    decltype(&rvg_graphics_device_region_section) section = nullptr;
    decltype(&rvg_graphics_device_move_memory) moveMemory = nullptr;
    decltype(&rvg_graphics_device_mmio_read) read = nullptr;
    decltype(&rvg_graphics_device_mmio_write_taking) write = nullptr;
    decltype(&rvg_graphics_device_doorbell_write) ring = nullptr;
    decltype(&rvg_graphics_device_set_doorbell) listen = nullptr;
    decltype(&rvg_graphics_device_display_frame_at) frame = nullptr;
    decltype(&rvg_display_frame_release) releaseFrame = nullptr;
    decltype(&rvg_status_message) message = nullptr;
    decltype(&rvg_quiesce_for_exit) quiesce = nullptr;
    decltype(&rvg_window_host) speak = nullptr;  // ours as well: we speak with the person, not the library
    decltype(&rvg_gpus) cards = nullptr;  // ours

    // `path` has to be a full path. The library stays loaded: its threads outlive the device.
    static Result<Library> Load(const std::wstring& path);
};

}  // namespace WM::Gpu
