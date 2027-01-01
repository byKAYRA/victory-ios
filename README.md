<p align="center">
  <img src="docs/app-icon.png" width="140" height="140" alt="Victory-iOS">
</p>

<h1 align="center">Victory-iOS</h1>

Experimental iOS (ARM64 / Metal) port and bring-up project targeting an Xbox Series title on iPhone 13 (Apple A15 Bionic, Apple8 GPU, 4 GB RAM, 16 KiB pages, iOS 27.2.1) with SideStore, GetMoreRam, LocalDevVPN, and built-in JIT.

This repository contains no copyrighted game files or translated shaders. All builds use `GameAssets=0`.

> **Project status: paused, not playable.** I am no longer actively working on this. I'm leaving it public in case someone wants to learn from it or take it further. Forks are welcome under GPL-3.0-or-later.
 
## Steps Completed

1. Initial iOS bring-up and hardware probe
   - Built an unsigned `.ipa` via GitHub Actions for SideStore sideloading.
   - Verified Apple8 Metal capabilities (`bc=0`, `mesh=1`, unified memory), `mach_vm_allocate` / `mach_vm_remap` aliasing, memory footprint reporting, and live `CAMetalLayer` presentation.

2. Memory host, PE inspection, and VFS foundation
   - Added `victory-platform`, `victory-pe`, and `victory-hle-ios` (LZFSE VFS reader via `-lcompression`).
   - Added `UIScene` lifecycle support for iOS 27.2 SDK and stripped restricted entitlements that prevented SideStore launch.
   - Added sparse RPF9 TOC stubs (`.rpftoc`) and an on-demand LAN HTTP Range block cache (`lan_range`) so large archives do not need to reside fully on device.

3. Engine port to iOS SDK
   - Ported FEXCore, D3D12-on-Metal, and supporting runtime modules to build for `aarch64-apple-ios`.
   - Replaced macOS-only APIs (`std::jthread`, `libproc`, macOS 26 Metal sparse/d24s8 paths, `displaySyncEnabled`, desktop CoreAudio) with iOS-compatible implementations and stubs.
   - Added `MetalFX.framework`, `-lz`, and `__clear_cache` via `sys_icache_invalidate`.

4. Built-in JIT integration
   - Integrated `MadeiraJITHelper.appex` and `StikJIT.xcframework` with a dual-mapped RW/RX code buffer.
   - Updated FEXCore Arm64 emitters, label binding, block linkers, and self-modifying writes to write through the RW alias.
   - Added a pairing file reset and re-pick button in the app UI.
   - Added unbuffered diagnostic logs (`boot_trace.log`, `engine.log`, `jit_helper.log`, `last_breath.log`).

5. ARM64 ABI, COM thunks, SEH, and graphics bring-up
   - Thunked GDK, XMem, audio, storage, DXGI, and D3D12 Xbox proxy COM vtables and guest callbacks for ARM64 execution.
   - Added ARM64 SEH dispatch and exports (`RaiseException`, `RtlRaiseException`, `RtlCaptureStackBackTrace`).
   - Added software BC1-BC7 decoding for A15 (`bc=0`), dual-source blend handling, lazy MSL loading, and source freeing after Metal compilation.
   - Added RemoteIO audio output, aspect-fit presentation, auto-hide HUD, and a virtual touch gamepad.
   - Added LAN Wi-Fi sync (`tools/lan_serve.py`) and offline shader manifest auto-detection.

6. Virtual address space and RAM reductions
   - Disabled FEXCore L2 lookup cache and capped L1 lookup cache to 2 MiB per thread on iOS.
   - Kept JIT pools in low virtual address space (16 MiB initial, 32 MiB max, plus reserved slots) and turned off TSO for JIT stability.
   - Enabled `prepare_on_bind` PSO deferral, lazy `PipelineState::Cold`, and trimmed refused PSO records.
   - Disabled the artificial footprint cap self-exit and wired real Metal GPU memory reporting/release.
   - Capped console descriptor heap guard padding (`LEONIDA_HEAP_GUARD_MB=4`) and GPU arena (`LEONIDA_ARENA_MB=96`).
   - Lowered BC texture memory with `GTA6RT_METAL_BC_MIP_DROP=2`, `GTA6RT_METAL_TITLE_BACK_MB=48`, and `GTA6RT_METAL_REPLACED_RELEASE_S=2`.
   - Switched `ConsoleHeap::mirror` and `made` to demand-zero `VirtualAlloc`, marked host-only `dstorage` and `silent_audio` workers as non-guest threads, wired `XMemVirtualAlloc(MEM_RESET)` to `MADV_FREE`, raised fence mirror polling to 150 ms on iOS, and set `MallocMediumZone=0` via `Info.plist`.

7. Stall and deadlock fixes
   - Removed the 38.9 s `VM_REGION_EXTENDED_INFO` walk stall in `vm.cpp` on iOS.
   - Added FEX ARM64 `MONITORX/MWAITX` sleep with configurable minimum wait.
   - Added `title_window_mutex`, `shadow_mutex`, and `ShadowPages::refresh` / `extend` phase tracking to `[stall]` diagnostics.
   - Guarded `ShadowPages` `VirtualQuery` loops and skipped `ShadowPages` SRWLOCK when VEH is disabled on iOS (`!watch_`).

## Current Status

The game is not playable: the screen stays black.

- Furthest documented run (commit `eedc4ea` with an expanded local shader set): reached the `landing` stage after about 31 s with no Jetsam kill, but only blit draws were issued. Memory was still critical (footprint 2239 MiB).
- The next build disabled slot-133 import and crashed with `E_OUTOFMEMORY`; reverted in `007de7e`.
- Later builds (through K) have no recorded device results.

## Recent Changes (builds C-K, not verified on device)

- Slot-133: import re-enabled, host windows deduplicated, lazy residency.
- Memory: smaller iOS JIT pools, deferred committed render targets, deduplicated PSO stream records.
- Stability: hardened XTaskQueue guest dispatch, thunked guest XAsyncWork, Sleep(0) backoff.
- Diagnostics: fence mirror logs, PSO cache counters, thread dumps and guest stack traces on stalls.

## Where to Pick Up

- Build the latest commit and record a fresh baseline log.
- Find out why only blit draws are issued after the `landing` stage.
- Reduce memory use; slot-133 windows were the largest item (~393 MiB) in the furthest documented run.
- Fix the stale LAN cache bitmap: recreating a stub file does not delete `run/lan_cache/*.bm`.
- See `docs/` for working notes.

## Build

Unsigned `.ipa` packages are built via `.github/workflows/build-ipa.yml` on `macos-15-intel` with `GameAssets=0`.

## Acknowledgments

This project builds on code, libraries, and design references from the following projects:

- Leonida (`GPL-3.0-or-later`) - D3D12 translation layer, Xbox shims, and portable runtime components under `engine/d3d12_vulkan`, `engine/d3d12_metal`, `engine/portable`, and `engine/shims_gdk`.
- VIctory and the `cool_fox` fork (`GPL-3.0-or-later`) - rect-list/format conversion logic ported in `engine/metal` and XMA audio behavior notes referenced in `engine/media`.
- FEX-Emu (`MIT`) - x86-64 to ARM64 JIT core under `engine/third_party/fex`.
- Madeira (`camhoc/Madeira`) and StikJIT - built-in iOS JIT helper integration (`MadeiraJITHelper`, `madeira-jit.js`, `StikJIT.xcframework`).
- [omonkeyz/xbox-emulator](https://github.com/omonkeyz/xbox-emulator) (`LGPL-2.1-or-later`) - Rust `xma` decoder crate under `engine/xma/third_party/xma`, based on FFmpeg's `libavcodec/wmaprodec.c`.
- Microsoft DirectX-Headers and xtaskqueue (`MIT`) - under `engine/third_party/DirectX-Headers` and `engine/shims_gdk/xtaskqueue`.
- Khronos Vulkan-Headers (`Apache-2.0`) - under `engine/third_party/Vulkan-Headers`.
- Xenia (`BSD-3-Clause`, reference only) - consulted for XMA context semantics in `engine/xma`.

## Legal

No game files are included. This project is not affiliated with or endorsed by any game publisher or platform owner.

## License

Licensed under the GNU General Public License v3.0 or later (`GPL-3.0-or-later`). See [LICENSE](LICENSE).

Third-party components under `engine/` retain their respective licenses as noted in their directories.
