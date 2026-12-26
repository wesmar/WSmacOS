# Third-party parts

WSmacOS is its own program under its own licence. What it carries of other projects, and where my changes of them are:

| Part | From | Licence | My changes |
|---|---|---|---|
| `WSmacOS.dll`, `ReimsGraphics.kext`, `RgfxGate.kext` | [reims-vgpu](https://github.com/steelbrain/reims-vgpu) by Anees Iqbal | GPL-2.0-or-later OR LGPL-3.0-or-later | `third_party/reims-vgpu/wsmacos.patch` |
| Metal to Vulkan runtime inside that DLL | [metal2vulkan](https://github.com/steelbrain/metal2vulkan) by Anees Iqbal | GPL-2.0-or-later OR LGPL-3.0-or-later | `third_party/metal2vulkan/wsmacos.patch` |
| Memory allocator inside that DLL, 3.7.3 | [mimalloc](https://github.com/microsoft/mimalloc) by Daan Leijen, Microsoft, through the Rust crate `mimalloc` | MIT | none |
| `Graft.kext` 0.4.1 | Graft by Anees Iqbal, the folder `guest/graft` of reims-vgpu | GPL-2.0-or-later OR LGPL-3.0-or-later | none |
| `MacHyperVSupportMonterey.kext` 1.0.1 | [MacHyperVSupport](https://github.com/acidanthera/MacHyperVSupport) by Goldfish64 | BSD-3-Clause | `third_party/MacHyperVSupport/wsmacos.patch` |
| ACPI tables in `boot/ACPI` | [OSX-Hyper-V](https://github.com/Qonfused/OSX-Hyper-V) by Goldfish64 and Cory Bennett | BSD-3-Clause | none |
| `Lilu.kext` 1.7.2, `VirtualSMC.kext` 1.3.8 | [Lilu](https://github.com/acidanthera/Lilu), [VirtualSMC](https://github.com/acidanthera/VirtualSMC) by vit9696 and Acidanthera | BSD-3-Clause | none |
| `third_party/edk2`: the UEFI declarations for my own loader, `WSBoot.efi` | [EDK II](https://github.com/tianocore/edk2), MdePkg | BSD-2-Clause-Patent | none |
| `third_party/puff` | zlib by Mark Adler | zlib | none |

## The exact sources

This is the complete source of everything in this version of WSmacOS that is under the GPL or the LGPL, and of the driver for Hyper-V:

| Project | Commit | With |
|---|---|---|
| reims-vgpu, with Graft in `guest/graft` | [`b265c907b473b9a7c7d022473dd4379e6ec70ee9`](https://github.com/steelbrain/reims-vgpu/tree/b265c907b473b9a7c7d022473dd4379e6ec70ee9) | `third_party/reims-vgpu/wsmacos.patch` |
| metal2vulkan | [`2d78d33a4aeacb7a25ba39c3d42dea265a008d6a`](https://github.com/steelbrain/metal2vulkan/tree/2d78d33a4aeacb7a25ba39c3d42dea265a008d6a) | `third_party/metal2vulkan/wsmacos.patch` |
| MacHyperVSupport | [`cafcd34daea5e58633112a1e63cef1f07bbc8404`](https://github.com/acidanthera/MacHyperVSupport/tree/cafcd34daea5e58633112a1e63cef1f07bbc8404) | `third_party/MacHyperVSupport/wsmacos.patch` |

`Cargo.lock` of reims-vgpu names every Rust library in the DLL with its version. The patches are in the
[repository of WSmacOS](https://github.com/wesmar/WSmacOS/tree/main/third_party). If one of these places is ever gone, write to me and
you get the sources from me.


## WSmacOS.dll is reims-vgpu

`WSmacOS.dll` is the graphics library reims-vgpu with the changes named above. In its own project it is called
`reims_vgpu_c.dll`. It is free software under `GPL-2.0-or-later OR LGPL-3.0-or-later`, whose texts are in `licenses.txt`, and
WSmacOS.exe talks to it only through its C API, `third_party/reims-vgpu/include/reims_vgpu.h`. You may change it, build it and
put it in the place of mine, or name another one with `WSmacOS.exe start --graphics <dll>`.

To build it, take reims-vgpu at the commit above, apply the patch, put metal2vulkan with its patch beside it in a folder
`metal2vulkan`, and run:

```
set CARGO_PROFILE_RELEASE_LTO=fat
set CARGO_PROFILE_RELEASE_CODEGEN_UNITS=1
cargo rustc --release --lib -p reims-vgpu-c --crate-type cdylib --target x86_64-pc-windows-msvc
```

I built it with `rustc 1.99.0-nightly 4eccbe999` with LLVM 24, package `0913b18e489a-2-llvmorg-24-init-3796-g20e97c4b` of
Chromium's Rust toolchain, and the MSVC tools. `rust-toolchain.toml` of reims-vgpu names `nightly-2026-11-03` instead, which
I have not tried.

`third_party/reims-vgpu/WSmacOS.dll.rc` is what its properties say. Compiled with `rc.exe`, it goes in with
`-- -C link-arg=WSmacOS.dll.res`.

## The drivers for macOS

`Graft.kext`, `ReimsGraphics.kext` and `RgfxGate.kext` are built on a Mac, also on one that runs in WSmacOS, with Apple's
command line tools: `make set` in the folder `guest` of reims-vgpu, after the patch. `MacHyperVSupportMonterey.kext` has an Xcode project
of its own. I build it with clang, ld64 and MacKernelSDK, for x86-64 and macOS 12 or newer. `kext/HyperVSha256Blocks.S` of WSmacOS goes
into its folder `MacHyperVSupport/CPU` first.

Nothing of Apple's is part of WSmacOS. The user's own computer loads macOS from Apple's servers.
