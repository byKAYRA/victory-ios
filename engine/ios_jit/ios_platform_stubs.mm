#import <QuartzCore/CAMetalLayer.h>
#include <libkern/OSCacheControl.h>
#include <stdint.h>
#include <stdlib.h>

extern "C" {

static void* g_ios_window_layer = nullptr;

void gta6rt_ios_set_window_layer(void* layer) {
    g_ios_window_layer = layer;
}

typedef struct gta6rt_mac_window {
    uint32_t width;
    uint32_t height;
    int visible;
} gta6rt_mac_window;

gta6rt_mac_window* gta6rt_mac_window_create(const char*, uint32_t width, uint32_t height, int visible) {
    auto* w = static_cast<gta6rt_mac_window*>(calloc(1, sizeof(gta6rt_mac_window)));
    if (w) {
        w->width = width ? width : 1280;
        w->height = height ? height : 720;
        w->visible = visible;
    }
    return w;
}

void gta6rt_mac_window_destroy(gta6rt_mac_window* window) {
    free(window);
}

int gta6rt_mac_window_alive(const gta6rt_mac_window* window) {
    return window != nullptr ? 1 : 0;
}

void* gta6rt_mac_window_metal_layer(gta6rt_mac_window*) {
    return g_ios_window_layer;
}

int gta6rt_mac_window_client_pixels(const gta6rt_mac_window* window, uint32_t* width, uint32_t* height) {
    if (!window) return 0;
    if (width) *width = window->width;
    if (height) *height = window->height;
    return 1;
}

int gta6rt_mac_window_visible(const gta6rt_mac_window* window) {
    return window && window->visible ? 1 : 0;
}

void gta6rt_mac_window_set_title(gta6rt_mac_window*, const char*) {}

void gta6rt_mac_window_set_client_size(gta6rt_mac_window* window, uint32_t width, uint32_t height) {
    if (window) {
        window->width = width;
        window->height = height;
    }
}

int gta6rt_mac_window_close_requested(const gta6rt_mac_window*) {
    return 0;
}

gta6rt_mac_window* gta6rt_mac_window_find_largest(const gta6rt_mac_window*) {
    return nullptr;
}

int gta6rt_mac_window_pump_events(double) {
    return 0;
}

void gta6rt_mac_window_set_main_wait_ms(uint32_t) {}

__attribute__((weak_import)) int gta6rt_d3d12_metal_gpu_memory_report(void* out);
__attribute__((weak_import)) uint64_t gta6rt_d3d12_metal_gpu_memory_release(uint64_t max_bytes);

int gta6rt_gpu_memory_report(void* out) {
    if (gta6rt_d3d12_metal_gpu_memory_report) return gta6rt_d3d12_metal_gpu_memory_report(out);
    return 0;
}

uint64_t gta6rt_gpu_memory_release(uint64_t max_bytes) {
    if (gta6rt_d3d12_metal_gpu_memory_release) return gta6rt_d3d12_metal_gpu_memory_release(max_bytes);
    return 0;
}

void __clear_cache(void* beg, void* end) {
    if (end > beg) {
        sys_icache_invalidate(beg, (size_t)((const char*)end - (const char*)beg));
    }
}

}  // extern "C"
