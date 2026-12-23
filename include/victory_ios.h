#ifndef VICTORY_IOS_H
#define VICTORY_IOS_H

#include <stdint.h>
#include <stdbool.h>
#import "MemoryHostClient.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool metal_ok;
    bool supports_mesh_shaders;
    bool supports_apple7;
    bool supports_apple8;
    bool zero_copy_ok;
    bool vm_remap_ok;
    bool increased_memory_entitlement;
    uint32_t platform_tests_passed;
    uint32_t platform_tests_total;
    uint32_t vfs_tests_passed;
    uint32_t vfs_tests_total;
    uint64_t recommended_working_set_mb;
    uint64_t max_buffer_length_mb;
    uint64_t phys_footprint_mb;
    uint64_t available_memory_mb;
    char device_name[128];
    char status_msg[256];
} VictoryProbeResult;

typedef struct {
    bool ok;
    uint16_t machine;
    uint32_t sections;
    uint32_t import_modules;
    uint32_t import_symbols;
    uint32_t size_of_image_mb;
    uint32_t entry_rva;
    bool has_tls;
    bool has_pdata;
    char summary[256];
} VictoryPeSummary;

/// Runs the Phase 3 Apple Silicon / Metal / victory-platform / VFS diagnostics on iOS.
VictoryProbeResult victory_ios_run_probe(void);

/// Inspects a PE32+ image (`game_scarlett_master.exe` or DLL) on iOS using `victory-pe`.
VictoryPeSummary victory_ios_inspect_pe(const char *path);

/// Presents a single Metal clear frame onto the given CAMetalLayer pointer.
bool victory_ios_render_layer(void *ca_metal_layer);

/// Unpacks a VVFS0001 compressed file (`*.vvfs`) into a raw file for the engine.
bool victory_ios_unpack_vvfs(const char *src_vvfs, const char *dst_raw);

/// Checks if CS_DEBUGGED is set (StikDebug JIT enabled).
bool jit_check_debugged(void);

/// Arms SIGTRAP fallback so unanswered BRK #0xf00d returns 0 instead of crashing.
void jit_arm_trap_fallback(void);

/// Launches game_scarlett_master.exe on iOS via FEXCore + D3D12-on-Metal.
int gta6rt_ios_launch(const char *exe_path, const char *package_dir, const char *run_dir, void *metal_layer);

/// Sends virtual touch gamepad state (GameInput button bitmask + sticks/triggers) to GameInput shim.
void gta6rt_gameinput_virtual_state(uint32_t buttons, float lx, float ly, float rx, float ry, float lt, float rt);

#ifdef __cplusplus
}
#endif

#endif
