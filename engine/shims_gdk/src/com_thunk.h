#pragma once

#include <gta6rt/isa.h>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>

namespace rt::gdk {

#if defined(__x86_64__)
template <size_t N>
inline const void* const* thunk_com_vtable(const void* const (&raw)[N], const char*) {
    return raw;
}
#else
namespace com_thunk_detail {
constexpr size_t kMaxComThunkSlots = 256;
inline const void* g_targets[kMaxComThunkSlots]{};
inline size_t g_next_slot = 0;
inline std::mutex g_mu;
inline std::unordered_map<const void* const*, const void* const*> g_cache;

template <size_t I>
void com_thunk_trampoline(gta6rt_guest_frame* f, void*) {
    using Fn8 = uint64_t (*)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);
    auto fn = reinterpret_cast<Fn8>(const_cast<void*>(g_targets[I]));
    const uint64_t* sp = reinterpret_cast<const uint64_t*>(f->rsp);
    const bool safe_sp = f->rsp && ((f->rsp & 0x3fff) <= (0x4000 - 9 * 8));
    const uint64_t a4 = safe_sp ? sp[5] : 0;
    const uint64_t a5 = safe_sp ? sp[6] : 0;
    const uint64_t a6 = safe_sp ? sp[7] : 0;
    const uint64_t a7 = safe_sp ? sp[8] : 0;
    f->rax = fn(f->rcx, f->rdx, f->r8, f->r9, a4, a5, a6, a7);
}

template <size_t... Is>
const gta6rt_frame_handler* table_impl(std::index_sequence<Is...>) {
    static const gta6rt_frame_handler table[] = {&com_thunk_trampoline<Is>...};
    return table;
}

inline const gta6rt_frame_handler* table() {
    return table_impl(std::make_index_sequence<kMaxComThunkSlots>{});
}

inline const void* const* wrap_vtable(const void* const* raw, size_t count, const char* label) {
    std::lock_guard<std::mutex> lock(g_mu);
    if (auto it = g_cache.find(raw); it != g_cache.end()) return it->second;
    auto* out = new const void*[count]{};
    const auto* tbl = table();
    for (size_t i = 0; i < count; ++i) {
        if (!raw[i]) continue;
        if (g_next_slot >= kMaxComThunkSlots) {
            std::fprintf(stderr, "[rt] shims_gdk: ERROR com_thunk limit %zu exceeded for %s[%zu]\n",
                         kMaxComThunkSlots, label ? label : "com", i);
            break;
        }
        const size_t slot = g_next_slot++;
        g_targets[slot] = raw[i];
        char name[96];
        std::snprintf(name, sizeof name, "%s[%zu]", label ? label : "com", i);
        gta6rt_thunk_desc desc{};
        desc.kind = GTA6RT_THUNK_FRAME;
        desc.fn = reinterpret_cast<const void*>(tbl[slot]);
        desc.debug_name = strdup(name);
        gta6rt_gva addr = 0;
        const gta6rt_status st = gta6rt_isa_make_thunk(&desc, &addr);
        if (st != GTA6RT_OK) {
            std::fprintf(stderr, "[rt] shims_gdk: ERROR make_thunk failed for %s (%d)\n", name, int(st));
            continue;
        }
        out[i] = reinterpret_cast<const void*>(static_cast<uintptr_t>(addr));
    }
    g_cache.emplace(raw, out);
    return out;
}
}  // namespace com_thunk_detail

template <size_t N>
inline const void* const* thunk_com_vtable(const void* const (&raw)[N], const char* label) {
    return com_thunk_detail::wrap_vtable(raw, N, label);
}
#endif

}  // namespace rt::gdk
