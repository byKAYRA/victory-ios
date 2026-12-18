# Victory-iOS

Experimental iOS / Apple Silicon port research & bring-up for running Xbox Series titles natively on iOS via Metal + ARM64.

## Milestone 1 (Current)
Builds an unsigned `.ipa` (`VictoryiOS-unsigned.ipa`) via GitHub Actions (`macos-15`) for sideloading with **SideStore** on **iPhone 13 (A15, iOS 27.2)**.

What Milestone 1 verifies on real hardware:
- `MTLDevice` capabilities (`Apple7` / `Apple8`, Mesh Shaders, `maxBufferLength`, `recommendedMaxWorkingSetSize`)
- Unified Memory zero-copy `MTLBuffer` (`newBufferWithBytesNoCopy` + `StorageModeShared`)
- `mach_vm_allocate` + `mach_vm_remap` physical page aliasing
- iOS Jetsam memory footprint & available memory (`os_proc_available_memory`)
- Live `CAMetalLayer` presentation from Rust

> **Note:** Milestone 1 is a hardware/runtime bring-up probe; it does not boot the game yet.
