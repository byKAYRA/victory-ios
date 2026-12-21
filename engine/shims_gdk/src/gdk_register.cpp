#include <windows.h>

#include <gta6rt/abi.h>
#include <gta6rt/isa.h>
#include <gta6rt/shims.h>
#include <XTaskQueue.h>

#include <cstdlib>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "com_shim.h"
#include "shims.h"
#include "silent_audio.h"

namespace rt::gdk {

namespace {
struct Registered {
    const ::rt::shims::Entry* entries;
    size_t count;
};

std::vector<Registered>& tables() {
    static auto* t = new std::vector<Registered>;
    return *t;
}
}  // namespace

TableRegistration::TableRegistration(const ::rt::shims::Entry* entries, size_t count) {
    tables().push_back({entries, count});
}

void for_each_entry(void (*fn)(void* user, const ::rt::shims::Entry& entry), void* user) {
    for (const Registered& r : tables())
        for (size_t i = 0; i < r.count; ++i) fn(user, r.entries[i]);
}

}  // namespace rt::gdk

namespace rt::gdk {

namespace {
int32_t create_audio_enumerator(uint32_t cls_context, const ::rt::com_shim::Guid* riid, void** ppv) {
    if (!riid || !ppv) return static_cast<int32_t>(E_POINTER);
    return silent_audio::create_enumerator(cls_context, *reinterpret_cast<const GUID*>(riid), ppv);
}
}  // namespace

void register_com_classes() {
    static_assert(sizeof(GUID) == sizeof(::rt::com_shim::Guid));
    ::rt::com_shim::register_class(*reinterpret_cast<const ::rt::com_shim::Guid*>(&silent_audio::kClsidMMDeviceEnumerator),
                                   &create_audio_enumerator);
}

gta6rt_status register_all() {
    static std::once_flag once;
    static gta6rt_status result = GTA6RT_OK;
    std::call_once(once, [] {
        XTaskQueueSetGuestInvoker(
            [](uint64_t addr) -> bool {
                uint64_t base = 0;
                return ::rt::shims::mapped_image_base(addr, base);
            },
            [](uint64_t target, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4) -> uint64_t {
                return gta6rt_isa_call_guest4(target, a1, a2, a3, a4);
            });
        register_com_classes();
        struct Dll {
            std::vector<std::string> names;
            std::vector<gta6rt_shim_export> exports;
        };
        static auto* dlls = new std::map<std::string, Dll>;
        for (const auto& t : tables())
            for (size_t i = 0; i < t.count; ++i) {
                const auto& e = t.entries[i];
                Dll& d = (*dlls)[e.dll];
                d.names.emplace_back(e.name);
                gta6rt_shim_export x{};
                x.ordinal = 0;
                if (e.name[0] == '#') x.ordinal = static_cast<uint16_t>(std::strtoul(e.name + 1, nullptr, 10));
                x.kind = GTA6RT_SHIM_CODE_NATIVE;
                x.target = e.fn;
                d.exports.push_back(x);
            }
        for (auto& [name, d] : *dlls) {
            for (size_t i = 0; i < d.exports.size(); ++i) d.exports[i].name = d.names[i].c_str();
            d.exports.push_back({});
        }
        for (auto& [name, d] : *dlls) {
            const gta6rt_status s = gta6rt_shims_register_dll(name.c_str(), d.exports.data());
            if (s != GTA6RT_OK && result == GTA6RT_OK) result = s;
        }
    });
    return result;
}

}  // namespace rt::gdk

// On x86_64, tables hold ms_abi function pointers handed out as CODE_NATIVE.
// On arm64 (including iOS), we dispatch each entry through a templated GTA6RT_SHIM_CODE_FRAME trampoline.
#if !defined(__x86_64__)
namespace {
constexpr size_t kMaxGdkFrameSlots = 512;
void* g_gdk_frame_targets[kMaxGdkFrameSlots]{};

template <size_t I>
void gdk_frame_trampoline(gta6rt_guest_frame* f, void*) {
    using Fn8 = uint64_t (*)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);
    auto fn = reinterpret_cast<Fn8>(g_gdk_frame_targets[I]);
    const uint64_t* sp = reinterpret_cast<const uint64_t*>(f->rsp);
    const void* teb = gta6rt_isa_current_teb();
    uint64_t stack_base = 0;
    if (teb) std::memcpy(&stack_base, static_cast<const uint8_t*>(teb) + 0x08, sizeof(stack_base));
    const bool safe_sp = f->rsp && (stack_base > f->rsp
                                        ? (f->rsp + 9 * 8 <= stack_base)
                                        : ((f->rsp & 0x3fff) <= (0x4000 - 9 * 8)));
    const uint64_t a4 = safe_sp ? sp[5] : 0;
    const uint64_t a5 = safe_sp ? sp[6] : 0;
    const uint64_t a6 = safe_sp ? sp[7] : 0;
    const uint64_t a7 = safe_sp ? sp[8] : 0;
    f->rax = fn(f->rcx, f->rdx, f->r8, f->r9, a4, a5, a6, a7);
}

void* g_analytics_target = nullptr;
void gdk_analytics_sret_entry(gta6rt_guest_frame* f, void*) {
    struct Raw144 { uint8_t b[144]; };
    using Fn = Raw144 (*)();
    if (!f->rcx || !g_analytics_target) return;
    auto fn = reinterpret_cast<Fn>(g_analytics_target);
    *reinterpret_cast<Raw144*>(f->rcx) = fn();
    f->rax = f->rcx;
}

template <size_t... Is>
const gta6rt_frame_handler* gdk_trampoline_table_impl(std::index_sequence<Is...>) {
    static const gta6rt_frame_handler table[] = {&gdk_frame_trampoline<Is>...};
    return table;
}

const gta6rt_frame_handler* gdk_trampoline_table() {
    return gdk_trampoline_table_impl(std::make_index_sequence<kMaxGdkFrameSlots>{});
}
}  // namespace
#endif

extern "C" gta6rt_status gta6rt_shims_gdk_register(void) {
#if defined(__x86_64__)
    return rt::gdk::register_all();
#else
    static std::once_flag once;
    static gta6rt_status result = GTA6RT_OK;
    std::call_once(once, [] {
        XTaskQueueSetGuestInvoker(
            [](uint64_t addr) -> bool {
                uint64_t base = 0;
                return ::rt::shims::mapped_image_base(addr, base);
            },
            [](uint64_t target, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4) -> uint64_t {
                return gta6rt_isa_call_guest4(target, a1, a2, a3, a4);
            });
        rt::gdk::register_com_classes();
        struct Dll {
            std::vector<std::string> names;
            std::vector<gta6rt_shim_export> exports;
        };
        static auto* dlls = new std::map<std::string, Dll>;
        size_t slot = 0;
        const auto* table = gdk_trampoline_table();
        struct Ctx {
            std::map<std::string, Dll>* dlls;
            size_t* slot;
            const gta6rt_frame_handler* table;
        } ctx{dlls, &slot, table};
        rt::gdk::for_each_entry([](void* u, const ::rt::shims::Entry& e) {
            auto* c = static_cast<Ctx*>(u);
            if (*c->slot >= kMaxGdkFrameSlots) {
                std::fprintf(stderr, "[rt] shims_gdk: ERROR slot limit %zu exceeded dropping %s!%s\n",
                             kMaxGdkFrameSlots, e.dll, e.name);
                return;
            }
            Dll& d = (*c->dlls)[e.dll];
            d.names.emplace_back(e.name);
            gta6rt_shim_export x{};
            if (e.name[0] == '#') x.ordinal = static_cast<uint16_t>(std::strtoul(e.name + 1, nullptr, 10));
            x.kind = GTA6RT_SHIM_CODE_FRAME;
            if (std::strcmp(e.name, "XSystemGetAnalyticsInfo") == 0) {
                g_analytics_target = e.fn;
                x.target = reinterpret_cast<const void*>(&gdk_analytics_sret_entry);
            } else {
                g_gdk_frame_targets[*c->slot] = e.fn;
                x.target = reinterpret_cast<const void*>(c->table[(*c->slot)++]);
            }
            d.exports.push_back(x);
        }, &ctx);
        for (auto& [name, d] : *dlls) {
            for (size_t i = 0; i < d.exports.size(); ++i) d.exports[i].name = d.names[i].c_str();
            d.exports.push_back({});
        }
        for (auto& [name, d] : *dlls) {
            const gta6rt_status s = gta6rt_shims_register_dll(name.c_str(), d.exports.data());
            if (s != GTA6RT_OK && result == GTA6RT_OK) result = s;
        }
    });
    return result;
#endif
}
