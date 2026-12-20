#include "register.h"

#include "d3d12_compile_exit.h"
#include "shims.h"
#include "title_memory_probe.h"

#include <gta6rt/shims.h>

#include <cstdlib>
#include <cstring>
#include <mutex>
#include <vector>

namespace rt::d3d12_vulkan {
extern const rt::shims::Entry kD3d12XsExports[];
extern const std::size_t kD3d12XsExportCount;
}  // namespace rt::d3d12_vulkan

namespace rt::d3d12_vulkan {

void* find_export(const char* dll, const char* name) {
    for (std::size_t i = 0; i < kD3d12XsExportCount; ++i) {
        const rt::shims::Entry& e = kD3d12XsExports[i];
        if (!std::strcmp(e.dll, dll) && !std::strcmp(e.name, name)) return e.fn;
    }
    return nullptr;
}

std::size_t export_count() { return kD3d12XsExportCount; }

}  // namespace rt::d3d12_vulkan

#if !defined(__x86_64__)
#include <utility>
namespace {
constexpr size_t kMaxD3d12FrameSlots = 256;
void* g_d3d12_frame_targets[kMaxD3d12FrameSlots]{};

template <size_t I>
void d3d12_frame_trampoline(gta6rt_guest_frame* f, void*) {
    using Fn8 = uint64_t (*)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);
    auto fn = reinterpret_cast<Fn8>(g_d3d12_frame_targets[I]);
    const uint64_t* sp = reinterpret_cast<const uint64_t*>(f->rsp);
    const bool safe_sp = f->rsp && ((f->rsp & 0x3fff) <= (0x4000 - 9 * 8));
    const uint64_t a4 = safe_sp ? sp[5] : 0;
    const uint64_t a5 = safe_sp ? sp[6] : 0;
    const uint64_t a6 = safe_sp ? sp[7] : 0;
    const uint64_t a7 = safe_sp ? sp[8] : 0;
    f->rax = fn(f->rcx, f->rdx, f->r8, f->r9, a4, a5, a6, a7);
}

template <size_t... Is>
const gta6rt_frame_handler* d3d12_trampoline_table_impl(std::index_sequence<Is...>) {
    static const gta6rt_frame_handler table[] = {&d3d12_frame_trampoline<Is>...};
    return table;
}

const gta6rt_frame_handler* d3d12_trampoline_table() {
    return d3d12_trampoline_table_impl(std::make_index_sequence<kMaxD3d12FrameSlots>{});
}
}  // namespace
#endif

extern "C" gta6rt_status gta6rt_d3d12_vulkan_register(void) {
    static std::once_flag once;
    static gta6rt_status result = GTA6RT_OK;
    std::call_once(once, [] {
        rt::d3d12_vulkan::install_title_memory_probe();
        static auto* exports = new std::vector<gta6rt_shim_export>;
#if !defined(__x86_64__)
        const auto* table = d3d12_trampoline_table();
#endif
        for (std::size_t i = 0; i < rt::d3d12_vulkan::kD3d12XsExportCount; ++i) {
            const rt::shims::Entry& e = rt::d3d12_vulkan::kD3d12XsExports[i];
            gta6rt_shim_export x{};
            x.name = e.name;
            if (e.name[0] == '#') x.ordinal = static_cast<uint16_t>(std::strtoul(e.name + 1, nullptr, 10));
#if defined(__x86_64__)
            x.kind = GTA6RT_SHIM_CODE_NATIVE;
            x.target = e.fn;
#else
            if (i >= kMaxD3d12FrameSlots) {
                std::fprintf(stderr, "[rt] d3d12: ERROR slot limit %zu exceeded dropping %s\n", kMaxD3d12FrameSlots, e.name);
                continue;
            }
            x.kind = GTA6RT_SHIM_CODE_FRAME;
            g_d3d12_frame_targets[i] = e.fn;
            x.target = reinterpret_cast<const void*>(table[i]);
#endif
            exports->push_back(x);
        }
        exports->push_back({});
        result = gta6rt_shims_register_dll("d3d12_xs.dll", exports->data());
    });
    return result;
}

// A process that ends with its device alive (the host's watchdog or the title's exit, both _exit): the compiler threads
// are stopped and the session pipeline cache written, as ~Device would. GTA6RT_E_NOT_FOUND when no cache was written.
extern "C" gta6rt_status gta6rt_d3d12_vulkan_at_exit(uint32_t wait_ms) {
    rt::d3d12::stop_pipeline_compiles(wait_ms);
    return rt::d3d12::save_pipeline_caches_at_exit(wait_ms) ? GTA6RT_OK : GTA6RT_E_NOT_FOUND;
}
