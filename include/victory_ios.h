#ifndef VICTORY_IOS_H
#define VICTORY_IOS_H

#include <stdint.h>
#include <stdbool.h>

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
    uint64_t recommended_working_set_mb;
    uint64_t max_buffer_length_mb;
    uint64_t phys_footprint_mb;
    uint64_t available_memory_mb;
    char device_name[128];
    char status_msg[256];
} VictoryProbeResult;

/// Runs the Milestone 1 Apple Silicon / Metal / mach_vm diagnostics on iOS.
VictoryProbeResult victory_ios_run_probe(void);

/// Presents a single Metal clear+triangle frame onto the given CAMetalLayer pointer.
bool victory_ios_render_layer(void *ca_metal_layer);

#ifdef __cplusplus
}
#endif

#endif
