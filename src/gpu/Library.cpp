// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "gpu/Library.h"
#include "support/Config.h"
#include "support/Text.h"
#include <filesystem>

namespace WM::Gpu {

Result<Library> Library::Load(const std::wstring& path) {
    const HMODULE module = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!module) return Fail(ErrorText(Text::Format(IDS_ERR_LIBRARY, path), GetLastError()));
    Library library;
    std::wstring missing;
    const auto take = [&]<class F>(F& function, const char* name) {
        function = reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(module, name)));
        if (!function && missing.empty()) missing = FromUtf8(name);
    };
    take(library.create, "rvg_graphics_device_create");
    take(library.release, "rvg_graphics_device_release");
    take(library.reset, "rvg_graphics_device_reset");
    take(library.region, "rvg_graphics_device_region");
    take(library.section, "rvg_graphics_device_region_section");
    take(library.moveMemory, "rvg_graphics_device_move_memory");
    take(library.read, "rvg_graphics_device_mmio_read");
    take(library.write, "rvg_graphics_device_mmio_write_taking");
    take(library.ring, "rvg_graphics_device_doorbell_write");
    take(library.listen, "rvg_graphics_device_set_doorbell");
    take(library.frame, "rvg_graphics_device_display_frame_at");
    take(library.releaseFrame, "rvg_display_frame_release");
    take(library.message, "rvg_status_message");
    take(library.quiesce, "rvg_quiesce_for_exit");
    take(library.speak, "rvg_window_host");
    take(library.cards, "rvg_gpus");
    take(library.secondOpen, "rvg_graphics_device_scanouts_open");
    take(library.plug, "rvg_graphics_device_set_display_connected");
    take(library.sizes, "rvg_graphics_device_set_display_sizes");
    take(library.watch, "rvg_graphics_device_watch");
    take(library.target, "rvg_graphics_device_cut_target");
    take(library.releaseTarget, "rvg_cut_target_release");
    take(library.cut, "rvg_graphics_device_cut");
    take(library.pointerAt, "rvg_graphics_device_pointer_at");
    take(library.scroll, "rvg_graphics_device_scroll");
    take(library.counts, "rvg_write_counts");
    take(library.compile, "rvg_compile_helper");
    if (!missing.empty()) return Fail(Text::Format(IDS_ERR_LIBRARY_EXPORT, path, missing));
    return library;
}

int CompileShader() {
    const auto library = Library::Load(std::filesystem::path(ModulePath()).parent_path() / Config::kGraphicsLibrary);
    return library ? library->compile() : 1;
}

}  // namespace WM::Gpu
