#if !defined(__x86_64__)

#include <string.h>

#include <windows.h>

#include <gta6rt/isa.h>

#include "seh_internal.h"

// arm64 host: guest x86-64 state lives inside libFEXCore; capture/resume/unwind route through gta6rt_isa API 7.

extern "C" {

void seh_restore_raw(const seh::ctx_t* c) {
    if (!c) seh::fatal("RtlRestoreContext(NULL)");
    gta6rt_isa_unwind_guest_context(c);
}

void seh_restore_raw_ymm(const seh::ctx_t* c, const uint8_t*) {
    if (!c) seh::fatal("RtlRestoreContext(NULL)");
    gta6rt_isa_unwind_guest_context(c);
}

void NTAPI RtlCaptureContext(PCONTEXT ctx) {
    if (!ctx) return;
    memset(ctx, 0, sizeof *ctx);
    if (gta6rt_isa_capture_guest_context(reinterpret_cast<gta6rt_x64_context*>(ctx)) != GTA6RT_OK) {
        ctx->ContextFlags = CONTEXT_FULL;
    }
}

void WINAPI RaiseException(DWORD code, DWORD flags, DWORD count, const ULONG_PTR* args) {
    seh::rec_t r;
    memset(&r, 0, sizeof r);
    r.code = code;
    r.flags = flags & seh::kNonContinuable;
    if (count > GTA6RT_X64_EXCEPTION_MAX_PARAMS) count = GTA6RT_X64_EXCEPTION_MAX_PARAMS;
    if (args && count) {
        r.n_params = count;
        memcpy(r.params, args, count * sizeof(uint64_t));
    }
    alignas(16) seh::ctx_t c;
    memset(&c, 0, sizeof c);
    const bool captured = gta6rt_isa_capture_guest_context(&c) == GTA6RT_OK;
    if (captured) r.address = c.rip;
    if (seh::dispatch_exception(&r, &c) && captured) {
        gta6rt_isa_resume_guest_context(&c);
    }
}

void NTAPI RtlRaiseException(PEXCEPTION_RECORD rec) {
    if (!rec) seh::fatal("RtlRaiseException(NULL)");
    alignas(16) seh::ctx_t c;
    memset(&c, 0, sizeof c);
    const bool captured = gta6rt_isa_capture_guest_context(&c) == GTA6RT_OK;
    auto* r = reinterpret_cast<seh::rec_t*>(rec);
    if (captured && !r->address) r->address = c.rip;
    if (seh::dispatch_exception(r, &c) && captured) {
        gta6rt_isa_resume_guest_context(&c);
    }
}

void NTAPI RtlUnwindEx(PVOID target_frame, PVOID target_ip, PEXCEPTION_RECORD rec, PVOID retval,
                       PCONTEXT context, PUNWIND_HISTORY_TABLE history) {
    alignas(16) seh::ctx_t start;
    memset(&start, 0, sizeof start);
    if (gta6rt_isa_capture_guest_context(&start) != GTA6RT_OK) {
        seh::fatal("RtlUnwindEx: failed to capture guest context");
    }
    seh::unwind(reinterpret_cast<uint64_t>(target_frame), reinterpret_cast<uint64_t>(target_ip),
                reinterpret_cast<seh::rec_t*>(rec), reinterpret_cast<uint64_t>(retval),
                reinterpret_cast<seh::ctx_t*>(context), history, &start);
}

void NTAPI RtlUnwind(PVOID target_frame, PVOID target_ip, PEXCEPTION_RECORD rec, PVOID retval) {
    RtlUnwindEx(target_frame, target_ip, rec, retval, nullptr, nullptr);
}

WORD NTAPI RtlCaptureStackBackTrace(DWORD frames_to_skip, DWORD frames_to_capture, PVOID* backtrace_out, PDWORD hash) {
    if (hash) *hash = 0;
    if (!backtrace_out || frames_to_capture == 0) return 0;
    alignas(16) seh::ctx_t c;
    memset(&c, 0, sizeof c);
    if (gta6rt_isa_capture_guest_context(&c) != GTA6RT_OK) return 0;
    const uint32_t want = frames_to_skip + frames_to_capture;
    uint64_t pcs[128];
    const uint32_t cap = want < 128 ? want : 128;
    const uint32_t got = seh::backtrace(&c, pcs, cap);
    if (got <= frames_to_skip) return 0;
    const uint32_t out_n = got - frames_to_skip;
    uint32_t h = 0;
    for (uint32_t i = 0; i < out_n; ++i) {
        backtrace_out[i] = reinterpret_cast<PVOID>(pcs[frames_to_skip + i]);
        h ^= static_cast<uint32_t>(pcs[frames_to_skip + i] ^ (pcs[frames_to_skip + i] >> 32));
    }
    if (hash) *hash = h;
    return static_cast<WORD>(out_n);
}

}  // extern "C"

#endif
