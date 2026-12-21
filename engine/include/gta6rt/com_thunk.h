#pragma once

#include <gta6rt/isa.h>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <utility>

namespace rt::com_thunk {

#if defined(__x86_64__)
template <size_t N>
inline const void* const* thunk_com_vtable(const void* const (&raw)[N], const char*) {
    return raw;
}
inline const void* const* wrap_vtable(const void* const* raw, size_t, const char*) { return raw; }
inline void wrap_vtable_inplace(void**, size_t, const char*) {}
inline void patch_object_vtable(void*, size_t, const char*) {}
inline const void* make_typed_thunk(gta6rt_frame_handler fn, void*, const char*) {
    return reinterpret_cast<const void*>(fn);
}
inline const void* raw_method_of(const void* entry) { return entry; }
inline uint64_t read_stack_arg(const gta6rt_guest_frame*, size_t) { return 0; }
inline uint64_t current_guest_return_addr() { return 0; }
inline void set_guest_check(bool (*)(uint64_t)) {}
inline bool is_guest_addr(uint64_t) { return false; }
#else
namespace detail {

inline std::mutex& mutex() {
    static auto* m = new std::mutex;
    return *m;
}
inline std::unordered_map<const void* const*, const void* const*>& vtable_cache() {
    static auto* c = new std::unordered_map<const void* const*, const void* const*>;
    return *c;
}
inline std::unordered_map<const void*, const void*>& thunk_to_host() {
    static auto* m = new std::unordered_map<const void*, const void*>;
    return *m;
}
inline bool (*&guest_check_fn())(uint64_t) {
    static bool (*fn)(uint64_t) = nullptr;
    return fn;
}

inline uint64_t read_stack_arg_impl(const gta6rt_guest_frame* f, size_t idx) {
    if (!f || !f->rsp) return 0;
    const uint64_t addr = f->rsp + idx * 8;
    const void* teb = gta6rt_isa_current_teb();
    uint64_t stack_base = 0;
    if (teb) std::memcpy(&stack_base, static_cast<const uint8_t*>(teb) + 0x08, sizeof(stack_base));
    if (stack_base > f->rsp) {
        if (addr + 8 <= stack_base) {
            uint64_t val = 0;
            std::memcpy(&val, reinterpret_cast<const void*>(static_cast<uintptr_t>(addr)), sizeof(val));
            return val;
        }
        return 0;
    }
    // Fallback when TEB stack_base is unavailable: stay within the same 16 KiB page.
    if ((addr & ~uint64_t(0x3fff)) == (f->rsp & ~uint64_t(0x3fff)) && (addr & 0x3fff) <= (0x4000 - 8)) {
        uint64_t val = 0;
        std::memcpy(&val, reinterpret_cast<const void*>(static_cast<uintptr_t>(addr)), sizeof(val));
        return val;
    }
    return 0;
}

inline uint64_t& guest_return_addr_slot() {
    static thread_local uint64_t ret = 0;
    return ret;
}

struct ScopedGuestReturn {
    uint64_t prev;
    explicit ScopedGuestReturn(const gta6rt_guest_frame* f) : prev(guest_return_addr_slot()) {
        if (f && f->rsp) {
            guest_return_addr_slot() = read_stack_arg_impl(f, 0);
        }
    }
    ~ScopedGuestReturn() { guest_return_addr_slot() = prev; }
};

inline void com_thunk_trampoline(gta6rt_guest_frame* f, void* user) {
    ScopedGuestReturn guard(f);
    using Fn14 = uint64_t (*)(uint64_t, uint64_t, uint64_t, uint64_t,
                              uint64_t, uint64_t, uint64_t, uint64_t,
                              uint64_t, uint64_t, uint64_t, uint64_t,
                              uint64_t, uint64_t);
    auto fn = reinterpret_cast<Fn14>(user);
    f->rax = fn(f->rcx, f->rdx, f->r8, f->r9,
                read_stack_arg_impl(f, 5), read_stack_arg_impl(f, 6),
                read_stack_arg_impl(f, 7), read_stack_arg_impl(f, 8),
                read_stack_arg_impl(f, 9), read_stack_arg_impl(f, 10),
                read_stack_arg_impl(f, 11), read_stack_arg_impl(f, 12),
                read_stack_arg_impl(f, 13), read_stack_arg_impl(f, 14));
}

inline const void* make_slot_thunk_locked(const void* target, const char* name) {
    if (!target) return nullptr;
    gta6rt_thunk_desc desc{};
    desc.kind = GTA6RT_THUNK_FRAME;
    desc.fn = reinterpret_cast<const void*>(&com_thunk_trampoline);
    desc.user = const_cast<void*>(target);
    desc.debug_name = name ? name : "com";
    gta6rt_gva addr = 0;
    const gta6rt_status st = gta6rt_isa_make_thunk(&desc, &addr);
    if (st != GTA6RT_OK) {
        std::fprintf(stderr, "[rt] com_thunk: ERROR make_thunk failed for %s (%d)\n",
                     desc.debug_name, int(st));
        return nullptr;
    }
    const void* thunk_ptr = reinterpret_cast<const void*>(static_cast<uintptr_t>(addr));
    thunk_to_host()[thunk_ptr] = target;
    return thunk_ptr;
}

}  // namespace detail

inline uint64_t read_stack_arg(const gta6rt_guest_frame* f, size_t idx) {
    return detail::read_stack_arg_impl(f, idx);
}

inline uint64_t current_guest_return_addr() {
    return detail::guest_return_addr_slot();
}

inline void set_guest_check(bool (*fn)(uint64_t)) {
    detail::guest_check_fn() = fn;
}

inline bool is_guest_addr(uint64_t addr) {
    auto fn = detail::guest_check_fn();
    return fn && fn(addr);
}

inline const void* raw_method_of(const void* entry) {
    if (!entry) return nullptr;
    std::lock_guard<std::mutex> lock(detail::mutex());
    auto& map = detail::thunk_to_host();
    if (auto it = map.find(entry); it != map.end()) return it->second;
    return entry;
}

inline const void* make_typed_thunk(gta6rt_frame_handler fn, void* user, const char* name) {
    if (!fn) return nullptr;
    std::lock_guard<std::mutex> lock(detail::mutex());
    gta6rt_thunk_desc desc{};
    desc.kind = GTA6RT_THUNK_FRAME;
    desc.fn = reinterpret_cast<const void*>(fn);
    desc.user = user;
    desc.debug_name = name ? name : "com_typed";
    gta6rt_gva addr = 0;
    const gta6rt_status st = gta6rt_isa_make_thunk(&desc, &addr);
    if (st != GTA6RT_OK) {
        std::fprintf(stderr, "[rt] com_thunk: ERROR make_typed_thunk failed for %s (%d)\n",
                     desc.debug_name, int(st));
        return nullptr;
    }
    const void* thunk_ptr = reinterpret_cast<const void*>(static_cast<uintptr_t>(addr));
    if (user) detail::thunk_to_host()[thunk_ptr] = user;
    return thunk_ptr;
}

inline const void* const* wrap_vtable_locked(const void* const* raw, size_t count, const char* label) {
    if (!raw) return nullptr;
    auto& cache = detail::vtable_cache();
    if (auto it = cache.find(raw); it != cache.end()) return it->second;
    auto* out = new const void*[count]{};
    for (size_t i = 0; i < count; ++i) {
        if (!raw[i]) continue;
        // Skip entries already wrapped into FEXCore thunks.
        if (detail::thunk_to_host().count(raw[i])) {
            out[i] = raw[i];
            continue;
        }
        char name[96];
        std::snprintf(name, sizeof name, "%s[%zu]", label ? label : "com", i);
        out[i] = detail::make_slot_thunk_locked(raw[i], name);
    }
    cache.emplace(raw, out);
    return out;
}

inline const void* const* wrap_vtable(const void* const* raw, size_t count, const char* label) {
    if (!raw) return nullptr;
    std::lock_guard<std::mutex> lock(detail::mutex());
    return wrap_vtable_locked(raw, count, label);
}

inline void wrap_vtable_inplace(void** table, size_t count, const char* label) {
    if (!table) return;
    std::lock_guard<std::mutex> lock(detail::mutex());
    for (size_t i = 0; i < count; ++i) {
        if (!table[i]) continue;
        if (detail::thunk_to_host().count(table[i])) continue;
        char name[96];
        std::snprintf(name, sizeof name, "%s[%zu]", label ? label : "com", i);
        if (const void* t = detail::make_slot_thunk_locked(table[i], name)) {
            table[i] = const_cast<void*>(t);
        }
    }
}

inline void patch_object_vtable(void* obj, size_t count, const char* label) {
    if (!obj) return;
    std::lock_guard<std::mutex> lock(detail::mutex());
    auto** slot = reinterpret_cast<const void* const**>(obj);
    const void* const* raw = *slot;
    if (!raw) return;
    if (count > 0 && raw[0] && detail::thunk_to_host().count(raw[0])) return;
    *slot = wrap_vtable_locked(raw, count, label);
}

template <size_t N>
inline const void* const* thunk_com_vtable(const void* const (&raw)[N], const char* label) {
    return wrap_vtable(raw, N, label);
}

#endif

// Host-safe call through a COM object's vtable slot (unwraps FEXCore thunks back to raw ARM64 methods).
template <size_t Slot, typename Ret, typename... Args>
inline Ret host_call_com(void* obj, Args... args) {
    auto* const* vt = *reinterpret_cast<const void* const* const*>(obj);
    const void* fn_ptr = raw_method_of(vt[Slot]);
    using Fn = Ret (*)(void*, Args...);
    return reinterpret_cast<Fn>(const_cast<void*>(fn_ptr))(obj, args...);
}

// Host-safe IUnknown helpers (work identically on raw objects and objects patched with FEXCore thunks).
template <typename Obj, typename Riid>
inline long host_qi(Obj* obj, const Riid& riid, void** out) {
    return obj ? host_call_com<0, long>(static_cast<void*>(obj), &riid, out) : static_cast<long>(0x80004003L);
}
template <typename Obj>
inline unsigned long host_add_ref(Obj* obj) {
    return obj ? host_call_com<1, unsigned long>(static_cast<void*>(obj)) : 0ul;
}
template <typename Obj>
inline unsigned long host_release(Obj* obj) {
    return obj ? host_call_com<2, unsigned long>(static_cast<void*>(obj)) : 0ul;
}

}  // namespace rt::com_thunk
