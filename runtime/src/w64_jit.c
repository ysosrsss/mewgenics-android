/*
 * w64_jit.c - Clean-room bridge between the Win64 runtime (CPU / eh64 / HLE / SDL3 / GLES)
 * and the on-device Cranelift ARM64/x86-64 JIT backend (libmewjit.a / jit/).
 *
 * Compiled when W64_LAZY_JIT=1 (zero statically lifted game code in the APK).
 */
#ifdef W64_LAZY_JIT
#define _GNU_SOURCE
#include "w64.h"
#include "mew_build.h"
#include "eh64.h"
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/stat.h>
#ifdef __ANDROID__
#include <sys/system_properties.h>
#endif

/* ---- exact C ABI matching jit/src/cpu.rs ---- */
#define SE_OK 0
#define SE_TAIL_PENDING 257
#define SE_RETURN_PREDICTION_CAP64 256

typedef struct {
    uint64_t base, size;
    uint8_t *data;
    int32_t writable, _pad;
} SeRegion;

typedef struct {
    uint64_t guest_return, guest_rsp_after;
    void *host_continuation;
} SeReturnPrediction64;

typedef struct SeCpu SeCpu;
typedef int32_t (*SeDispatchFn64)(SeCpu *, uint64_t);
typedef int32_t (*SeNtFn64)(SeCpu *);
typedef int32_t (*SeCpuidFn64)(void *, uint32_t, uint32_t, uint32_t *);
typedef int32_t (*SeXgetbvFn64)(void *, uint32_t, uint64_t *);

struct SeCpu {
    uint64_t r[16];
    uint64_t rip;
    uint64_t flags;
    uint64_t defined_flags;
    uint8_t  xmm[16][16];
    SeRegion *regions;
    size_t   region_count;
    uint64_t steps;
    uint64_t step_limit;
    int32_t  error;
    int32_t  _pad0;
    SeDispatchFn64 dispatch;
    uint32_t call_depth;
    uint32_t call_limit;
    uint64_t gs_base;
    void    *platform_context;
    SeCpuidFn64  cpuid;
    SeXgetbvFn64 xgetbv;
    uint32_t last_error;
    uint32_t mxcsr;
    void    *execution_context;
    void    *safepoint;
    SeReturnPrediction64 return_predictions[SE_RETURN_PREDICTION_CAP64];
    uint32_t return_prediction_depth;
    uint32_t return_prediction_overflow;
    uint64_t return_prediction_hits;
    uint64_t return_prediction_misses;
    const void *call_table;      /* w64_jit_call_table() */
    size_t  *region_count_shared;
};

_Static_assert(sizeof(SeCpu) == 6704, "SeCpu size mismatch with jit/src/cpu.rs");
_Static_assert(offsetof(SeCpu, rip) == 128, "SeCpu.rip offset mismatch");
_Static_assert(offsetof(SeCpu, xmm) == 152, "SeCpu.xmm offset mismatch");
_Static_assert(offsetof(SeCpu, dispatch) == 448, "SeCpu.dispatch offset mismatch");
_Static_assert(offsetof(SeCpu, gs_base) == 464, "SeCpu.gs_base offset mismatch");
_Static_assert(offsetof(SeCpu, call_table) == 6688, "SeCpu.call_table offset mismatch");
_Static_assert(offsetof(SeCpu, mxcsr) == 500, "SeCpu.mxcsr offset mismatch");

/* Rust exports from jit/src/lib.rs */
extern void w64_jit_set_eh_hook(void *eh_call_fn);
extern void w64_jit_set_log_hook(void *log_fn);
extern void w64_jit_skip_va(uint64_t va);
extern void w64_jit_set_entry_hook(void *entry_hook_fn);
extern void w64_jit_clear_hooks(void);
extern void w64_jit_hook_va(uint64_t va);
extern const void *w64_jit_call_table(void);
extern void w64_jit_no_direct(uint64_t va);
extern const void *w64_jit_native(uint64_t va, SeNtFn64 f);
extern int32_t w64_jit_in_same_func(uint64_t func_va, uint64_t target);
extern int32_t w64_jit_step_raw(SeCpu *c, uint64_t target);
extern int32_t w64_jit_init(uint64_t image_base, const uint8_t *image_bytes, size_t image_size, const char *cache_dir);
extern int32_t w64_jit_call(SeCpu *c, uint64_t target);
extern int32_t w64_jit_call_raw(SeCpu *c, uint64_t target);
extern int32_t w64_jit_pretranslate(const uint8_t *exe, size_t exe_len, const char *cache_dir, int32_t threads,
                                    int32_t (*progress)(void *, int32_t, int32_t), void *ctx);
extern void w64_jit_stats(uint64_t *compiled_out, uint64_t *cached_out);

static void jit_log_cb(const char *msg)
{
    if (msg) w64_log("%s", msg);
}

extern void dispatch(CPU *c, uint64_t target);

/* ---- register sync between w64 CPU and Cranelift SeCpu ----
 * Twice for every call to the host, some 20,000 a frame in a fight. The flags stay out: no function gets or returns
 * anything in them (Win64), and nothing in the host reads them. */
static inline void sync_w64_to_se(SeCpu *sc, const CPU *c)
{
    memcpy(sc->r, &c->rax, 16 * sizeof(uint64_t));
    sc->rip = c->rip;
    sc->flags = 2;
    sc->defined_flags = 0x8D5;
    memcpy(sc->xmm, c->xmm, 16 * 16);
    sc->mxcsr = c->mxcsr ? c->mxcsr : 0x1F80u;
}

static inline void sync_se_to_w64(CPU *c, const SeCpu *sc)
{
    memcpy(&c->rax, sc->r, 16 * sizeof(uint64_t));
    c->rip = sc->rip;
    memcpy(c->xmm, sc->xmm, 16 * 16);
    c->mxcsr = sc->mxcsr;
}

/* Baseline x86-64 + SSE2 CPUID so CRT / game code stays on baseline 128-bit SSE2 paths. */
static int32_t se_cpuid_cb(void *ctx, uint32_t leaf, uint32_t subleaf, uint32_t *out)
{
    (void)ctx; (void)subleaf;
    out[0] = out[1] = out[2] = out[3] = 0;
    switch (leaf) {
    case 0:
        out[0] = 1;
        out[1] = 0x756e6547u; /* "Genu" */
        out[3] = 0x49656e69u; /* "ineI" */
        out[2] = 0x6c65746eu; /* "ntel" */
        break;
    case 1:
        out[0] = 0x000306A9u;
        out[1] = 0x00040800u;
        out[2] = 0u;
        out[3] = (1u << 0) | (1u << 4) | (1u << 5) | (1u << 6) | (1u << 8) | (1u << 11)
               | (1u << 15) | (1u << 23) | (1u << 24) | (1u << 25) | (1u << 26);
        break;
    case 0x80000000u:
        out[0] = 0x80000001u;
        break;
    case 0x80000001u:
        out[2] = 1u;
        out[3] = (1u << 29) | (1u << 20) | (1u << 11);
        break;
    default:
        break;
    }
    return 1;
}

static int32_t se_xgetbv_cb(void *ctx, uint32_t xcr, uint64_t *out)
{
    (void)ctx;
    *out = (xcr == 0) ? 0x3ull : 0ull; /* x87 + SSE */
    return 1;
}

/* Called by Cranelift JIT when a guest CALL/JMP lands outside the PE image
 * (HLE sentinels 0xE5E3xxxx, SDL3 dynapi, GLES thunks) or on a skipped host override VA. */
static int32_t se_dispatch_bridge(SeCpu *sc, uint64_t target)
{
    CPU *c = (CPU *)sc->execution_context;
    if (!c) c = w64_cpu();
    if (target >= w64_image_base && target < w64_image_base + w64_image_size && !w64_has_override(target)) {
        const uint8_t *b = (const uint8_t *)(uintptr_t)target;
        int ok_sz = (target + 7 < w64_image_base + w64_image_size);
        int rex = ok_sz && b[0] == 0x48;
        int is_thunk = ok_sz && b[rex] == 0xFF && b[rex + 1] == 0x25;
        if (!is_thunk) {
            sync_se_to_w64(c, sc);
            w64_fatal(c, "[jit] failed to compile guest target %#llx", (unsigned long long)target);
        }
    }
    uint64_t ret_addr = rd64(sc->r[4]);
    sync_se_to_w64(c, sc);
    dispatch(c, target);
    sync_w64_to_se(sc, c);
    sc->rip = ret_addr;
    return SE_OK;
}

/* C++ EH3/EH4 landing-pad wrapper invoked by Cranelift JIT for functions with .pdata EHANDLER/UHANDLER. */
static int32_t w64_jit_eh_call(SeCpu *sc, uint64_t func_va, SeNtFn64 func)
{
    es3_ehframe_t ef;
    jmp_buf jb;
    uint32_t saved_depth = sc->call_depth;
    uint64_t resume_pc = 0;
    CPU *cpu = (CPU *)sc->execution_context;
    es3_ehframe_t **top = cpu && cpu->hot ? cpu->hot->eh_top : es3_eh_top();
    ef = (es3_ehframe_t){ .prev = *top, .jb = &jb, .func = func_va };       /* es3_eh_push */
    *top = &ef;
    for (;;) {
        if (_setjmp(jb) == 0) {                     /* no signal mask: a system call per guest call otherwise */
            int32_t rc = resume_pc ? w64_jit_step_raw(sc, resume_pc) : func(sc);
            /* Stay inside this EH frame across intra-function chunked tail transitions. */
            while (rc == SE_TAIL_PENDING && sc->error == SE_OK && w64_jit_in_same_func(func_va, sc->rip)) {
                rc = w64_jit_step_raw(sc, sc->rip);
            }
            *top = ef.prev;
            return rc;
        }
        CPU *c = (CPU *)sc->execution_context;
        if (!c) c = w64_cpu();
        sc->call_depth = saved_depth;
        sc->error = SE_OK;
        sync_w64_to_se(sc, c);
        resume_pc = ef.resume;
    }
}

static void skip_override_cb(uint64_t va)
{
    w64_jit_skip_va(va);
}

/* ---- Null guards (found by MewDroid Duo) ----
 * A bug of the game itself: at the end of the night the adventure box picks up a cat that falls onto it and plays
 * "Cat_Placed_In_Box" on it. A cat that is in no scene yet gives make_sound a null scene (it reads [0+0x4b0]), and play_sound
 * then gets no object either. With a null first argument both return 0 instead, as make_sound does when it makes nothing:
 * the cat goes into the box without the sound. */
static int32_t jit_null_guard(SeCpu *sc, uint64_t va)
{
    if (sc->r[1]) return 0;                             /* there is an object: run the game's function */
    static int n;
    if (n < 30) { n++; w64_log("[null] %#llx called without an object: skipped (caller %#llx)", (unsigned long long)va, (unsigned long long)rd64(sc->r[4])); }
    sc->r[0] = 0;
    sc->rip = rd64(sc->r[4]);
    sc->r[4] += 8;
    return 1;
}
/* before translating: the check is part of the translated code of these two functions */
static void install_null_guards(const MewBuild *build)
{
    w64_jit_clear_hooks();
    if (!build) return;
    w64_jit_set_entry_hook((void *)(uintptr_t)jit_null_guard);
    w64_jit_hook_va(build->make_sound);
    w64_jit_hook_va(build->play_sound);
}

/* ---- malloc, free and realloc of the game's CRT, called straight from translated code ----
 * They only wrap HeapAlloc, HeapFree and HeapReAlloc. Going there takes two or three guest calls, a full register copy each way and
 * the import dispatch. Same heap, so blocks mix freely with HeapAlloc's. */
extern void *w64_heap_alloc(size_t n);
extern void  w64_heap_free(void *p);
extern void *w64_heap_realloc(void *p, size_t n);
static SeNtFn64 g_guest_malloc, g_guest_realloc;

static inline int32_t nat_ret(SeCpu *sc)
{
    sc->rip = rd64(sc->r[4]);
    sc->r[4] += 8;
    return SE_OK;
}
static int32_t nat_free(SeCpu *sc)
{
    w64_heap_free((void *)(uintptr_t)sc->r[1]);
    return nat_ret(sc);
}
static int32_t nat_malloc(SeCpu *sc)
{
    uint64_t n = sc->r[1];
    void *p = n <= 0xFFFFFFFFFFFFFFE0ull ? w64_heap_alloc(n ? n : 1) : NULL;
    if (!p) return g_guest_malloc(sc);      /* too big or no memory: errno and the new handler, as the CRT does it */
    sc->r[0] = (uint64_t)(uintptr_t)p;
    return nat_ret(sc);
}
static int32_t nat_realloc(SeCpu *sc)
{
    uint64_t p = sc->r[1], n = sc->r[2];
    void *q = p && n && n <= 0xFFFFFFFFFFFFFFE0ull ? w64_heap_realloc((void *)(uintptr_t)p, n) : NULL;
    if (!q) return g_guest_realloc(sc);     /* malloc, free or an error: the CRT's own way */
    sc->r[0] = (uint64_t)(uintptr_t)q;
    return nat_ret(sc);
}
/* runtime/src/mew_natives.c: the game's find in its string-keyed hash maps, and its memcmp */
extern uint32_t mew_memcmp(const void *a, const void *b, size_t n);
static int32_t nat_memcmp(SeCpu *sc)
{
    sc->r[0] = mew_memcmp((const void *)(uintptr_t)sc->r[1], (const void *)(uintptr_t)sc->r[2], (size_t)sc->r[8]);
    return nat_ret(sc);
}
extern uint64_t *mew_strmap_find(const uint8_t *map, uint64_t *ret, const uint8_t *key, uint64_t hash);
static int32_t nat_strmap_find(SeCpu *sc)
{
    sc->r[0] = (uint64_t)(uintptr_t)mew_strmap_find((const uint8_t *)(uintptr_t)sc->r[1], (uint64_t *)(uintptr_t)sc->r[2],
                                                    (const uint8_t *)(uintptr_t)sc->r[8], sc->r[9]);
    return nat_ret(sc);
}
/* memcpy and memmove, one function in the game */
static int32_t nat_memmove(SeCpu *sc)
{
    sc->r[0] = sc->r[1];
    memmove((void *)(uintptr_t)sc->r[1], (const void *)(uintptr_t)sc->r[2], (size_t)sc->r[8]);
    return nat_ret(sc);
}
enum { NAT_MALLOC, NAT_REALLOC, NAT_COUNT = 8 };
static const struct { size_t va; SeNtFn64 fn; } k_natives[NAT_COUNT] = {
    [NAT_MALLOC] = { offsetof(MewBuild, malloc), nat_malloc },
    [NAT_REALLOC] = { offsetof(MewBuild, realloc), nat_realloc },
    { offsetof(MewBuild, jmp_malloc), nat_malloc },
    { offsetof(MewBuild, free), nat_free },
    { offsetof(MewBuild, jmp_free), nat_free },
    { offsetof(MewBuild, strmap_find), nat_strmap_find },
    { offsetof(MewBuild, memcmp), nat_memcmp },
    { offsetof(MewBuild, memmove), nat_memmove },
};
static uint64_t native_va(int i) { return *(const uint64_t *)((const char *)mew_build + k_natives[i].va); }
/* before w64_jit_init: translated code calls these through the table, where install_natives puts the replacement */
static void announce_natives(void)
{
    if (!mew_build) return;
    for (int i = 0; i < NAT_COUNT; i++) w64_jit_no_direct(native_va(i));
}
static void install_natives(void)
{
    if (!mew_build) return;
    if (getenv("W64_ALLOCLOG") || getenv("W64_NO_OVERRIDES")) return;       /* the allocation log hangs from HeapAlloc */
    g_guest_malloc = (SeNtFn64)(uintptr_t)w64_jit_native(native_va(NAT_MALLOC), nat_malloc);
    if (!g_guest_malloc) return;
    for (int i = NAT_REALLOC; i < NAT_COUNT; i++) {
        SeNtFn64 game = (SeNtFn64)(uintptr_t)w64_jit_native(native_va(i), k_natives[i].fn);
        if (i == NAT_REALLOC) g_guest_realloc = game;
    }
    w64_log("[jit] malloc, free, realloc, memcmp, memcpy and the string-map find run on the host");
}

/* Translate a whole Mewgenics.exe into <cache_dir>, before the first start (menu of the app). */
int mew_pretranslate(const uint8_t *exe, size_t len, const char *cache_dir, int threads,
                     int32_t (*progress)(void *, int32_t, int32_t), void *ctx)
{
    uint32_t pe, entry, size, timestamp;
    uint64_t base;
    if (len < 4096) return -2;
    memcpy(&pe, exe + 0x3c, 4);
    if (pe > 3000) return -2;
    memcpy(&timestamp, exe + pe + 8, 4);
    memcpy(&entry, exe + pe + 24 + 16, 4);
    memcpy(&base, exe + pe + 24 + 24, 8);
    memcpy(&size, exe + pe + 24 + 56, 4);
    install_null_guards(mew_identify(base, size, entry, timestamp));
    return w64_jit_pretranslate(exe, len, cache_dir, threads, progress, ctx);
}

static int g_jit_ready;

int w64_jit_setup(const char *userdir)
{
    if (!w64_image_base || !w64_image_size) return -1;
    char cdir[1200];
    snprintf(cdir, sizeof cdir, "%s/jit_cache", userdir && *userdir ? userdir : ".");
    mkdir(cdir, 0777);
    w64_jit_set_log_hook((void *)(uintptr_t)jit_log_cb);
    w64_jit_set_eh_hook((void *)(uintptr_t)w64_jit_eh_call);
    w64_for_each_override(skip_override_cb);
    install_null_guards(mew_build);
    announce_natives();
#ifdef __ANDROID__
    char chk[92] = "";
    __system_property_get("debug.mew.jitcheck", chk);
    if (chk[0] == '1') { setenv("MEW_JIT_CHECK", "1", 1); cdir[0] = 0; w64_log("[jit] checking non-volatile registers"); }
#endif
    if (w64_jit_init(w64_image_base, (const uint8_t *)(uintptr_t)w64_image_base,
                     (size_t)w64_image_size, cdir) != 0) {
        w64_log("[jit] w64_jit_init failed");
        return -1;
    }
    install_natives();
    uint64_t comp = 0, cached = 0;
    w64_jit_stats(&comp, &cached);
    w64_log("[jit] Lazy JIT ready (base %#llx size %#llx, %llu cached functions from %s)",
            (unsigned long long)w64_image_base, (unsigned long long)w64_image_size,
            (unsigned long long)cached, cdir);
    g_jit_ready = 1;
    return 0;
}

static __thread SeCpu *t_secpu;

int w64_jit_dispatch(CPU *c, uint64_t target)
{
    if (!g_jit_ready) return 0;
    SeCpu *sc = t_secpu;
    SeCpu local_sc;
    if (!sc) {
        sc = calloc(1, sizeof(SeCpu));
        t_secpu = sc;
    } else {
        /* Nested host->guest callback (e.g. SDL audio callback, TLS callback, catch funclet):
         * use a fresh frame-local SeCpu so outer SeCpu call_depth/error stay intact. */
        memset(&local_sc, 0, offsetof(SeCpu, return_predictions));
        sc = &local_sc;
    }
    sc->dispatch = se_dispatch_bridge;
    sc->cpuid = se_cpuid_cb;
    sc->xgetbv = se_xgetbv_cb;
    sc->call_table = w64_jit_call_table();
    sc->call_limit = 16384;
    sc->step_limit = UINT64_MAX;
    sc->error = SE_OK;
    sc->execution_context = c;
    sc->gs_base = (uint64_t)(uintptr_t)w64_teb;     /* the same for the whole life of the thread */
    sync_w64_to_se(sc, c);

    int32_t rc = w64_jit_call(sc, target);
    sync_se_to_w64(c, sc);
    if (rc != SE_OK) {
        w64_fatal(c, "[jit] execution error rc=%d err=%d target=%#llx rip=%#llx",
                  rc, sc->error, (unsigned long long)target, (unsigned long long)sc->rip);
    }
    return 1;
}
#endif /* W64_LAZY_JIT */
