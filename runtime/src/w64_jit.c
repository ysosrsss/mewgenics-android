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
#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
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
extern void *w64_heap_alloc(size_t n);
extern void  w64_heap_free(void *p);
extern void *w64_heap_realloc(void *p, size_t n);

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
static inline int32_t skip_function(SeCpu *sc, uint64_t result)
{
    sc->r[0] = result;
    sc->rip = rd64(sc->r[4]);
    sc->r[4] += 8;
    return 1;
}
static int32_t null_guard(SeCpu *sc, uint64_t va)
{
    if (sc->r[1]) return 0;                             /* there is an object: run the game's function */
    static int n;
    if (n < 30) { n++; w64_log("[null] %#llx called without an object: skipped (caller %#llx)", (unsigned long long)va, (unsigned long long)rd64(sc->r[4])); }
    return skip_function(sc, 0);
}

/* What the game's std::string destructor does: a function that gets a string by value destroys it */
static void string_free(uint64_t s)
{
    uint64_t cap = rd64(s + 0x18);
    if (cap > 15) {
        uint64_t p = rd64(s);
        w64_heap_free((void *)(uintptr_t)(cap + 1 < 0x1000 ? p : rd64(p - 8)));     /* a big one is aligned by hand */
    }
    wr64(s + 0x10, 0); wr64(s + 0x18, 15); wr8(s, 0);
}

extern int mew_find_child(const uint8_t *node, const uint8_t *str, int below, uint64_t *found);     /* mew_natives.c */
static int32_t find_child(SeCpu *sc)
{
    uint64_t found;
    static int off = -1;
    if (off < 0) off = getenv("W64_NO_FAST_CHILD") != NULL;
    if (off) return 0;
    if (!mew_find_child((const uint8_t *)(uintptr_t)sc->r[1], (const uint8_t *)(uintptr_t)sc->r[2], sc->r[8] & 0xff, &found)) return 0;
    string_free(sc->r[2]);
    return skip_function(sc, found);
}

/* ---- Numbers the game reads from the save ----
 * It keeps some of its state only in the save's SQLite tables and asks for it in every frame ("SELECT data FROM properties
 * WHERE key = :key"): at home 17 % of the work of the game thread, for the same few numbers. Each time it prepares the
 * statement anew, and SQLite looks for a journal on the disk. So a number is remembered, and "no such key" too, until
 * something may have changed it. All of this must still be as it was when the game read it:
 *   the connection, and its count of changed rows (sqlite3.nTotalChange: every INSERT, UPDATE and DELETE counts),
 *   the count of files opened, written, renamed or deleted (another connection, another save),
 * and there is no transaction (sqlite3.autoCommit), which could still be rolled back. Only on the thread that draws.
 *   variant *sql_get(database *, variant *out, std::string table, const variant *key)
 *   variant: +0 type (0 nothing, 2 text, 5 number), +8 the number or a pointer to the text */
extern CPU *volatile w64_render_cpu;
extern _Atomic uint32_t w64_file_writes;
extern __thread uint32_t w64_file_asks;
typedef struct { uint64_t db, changes, value; uint32_t writes, type; char table[16], key[72]; } sql_entry_t;
static sql_entry_t g_sql[1024], g_sql_ask;
static uint64_t g_sql_out, g_sql_rsp;
static uint32_t g_sql_asks;
static uint64_t g_sql_hits, g_sql_misses;
static int g_sql_check;                     /* W64_SAVE_CHECK=1: read it anyway, and compare (sql_finalize) */
static sql_entry_t g_sql_was;

static sql_entry_t *sql_slot(const sql_entry_t *e)
{
    uint32_t h = 2166136261u;
    for (const char *p = e->table; *p; p++) h = (h ^ (uint8_t)*p) * 16777619u;
    for (const char *p = e->key; *p; p++) h = (h ^ (uint8_t)*p) * 16777619u;
    return &g_sql[(h ^ h >> 15) & 1023];
}
static int32_t sql_get(SeCpu *sc)
{
    static int off = -1;
    if (off < 0) { off = getenv("W64_NO_SAVE_CACHE") != NULL; g_sql_check = getenv("W64_SAVE_CHECK") != NULL; }
    if (off || sc->execution_context != (void *)w64_render_cpu) return 0;
    uint64_t db = rd64(sc->r[1]), out = sc->r[2], table = sc->r[8], key = sc->r[9], tlen = rd64(table + 0x10);
    g_sql_out = 0;
    if (!db || !rd8(db + 0x65) || rd32(key) != 2 || !rd64(key + 8) || rd64(table + 0x18) > 15) return 0;
    sql_entry_t *a = &g_sql_ask;
    const char *k = (const char *)(uintptr_t)rd64(key + 8);
    size_t klen = strnlen(k, sizeof a->key);
    if (klen == sizeof a->key || tlen >= sizeof a->table) return 0;
    memcpy(a->table, (const void *)(uintptr_t)table, tlen); a->table[tlen] = 0;
    memcpy(a->key, k, klen + 1);
    a->db = db; a->changes = rd64(db + 0x80); a->writes = w64_file_writes;
    const sql_entry_t *e = sql_slot(a);
    g_sql_was.db = 0;
    if (e->db == db && e->changes == a->changes && e->writes == a->writes && !strcmp(e->key, a->key) && !strcmp(e->table, a->table)) {
        g_sql_hits++;
        if (g_sql_check) { g_sql_was = *e; goto ask; }
        wr32(out, e->type);
        if (e->type) wr64(out + 8, e->value);
        string_free(table);
        return skip_function(sc, out);
    }
    g_sql_misses++;
ask:
    g_sql_out = out; g_sql_rsp = sc->r[4]; g_sql_asks = w64_file_asks;      /* sql_finalize sees the answer */
    return 0;
}
/* sqlite3_finalize: the statement of the read above has run to its end (SQLITE_DONE), and `out` has what it found */
static void sql_finalize(SeCpu *sc)
{
    if (!g_sql_out || sc->execution_context != (void *)w64_render_cpu) return;
    uint64_t out = g_sql_out, stmt = sc->r[1];
    g_sql_out = 0;
    sql_entry_t *a = &g_sql_ask;
    if (g_sql_was.db && stmt && rd64(stmt) == g_sql_was.db && rd32(g_sql_was.db + 0x50) == 101
        && (rd32(out) != g_sql_was.type || (g_sql_was.type && rd64(out + 8) != g_sql_was.value)))
        w64_log("[save] WRONG: %s.%s remembered %lld, is %lld", g_sql_was.table, g_sql_was.key, (long long)g_sql_was.value, (long long)rd64(out + 8));
    if (!stmt || rd64(stmt) != a->db || sc->r[4] >= g_sql_rsp || g_sql_rsp - sc->r[4] > 0x1000) return;
    if (rd32(a->db + 0x50) != 101 || !rd8(a->db + 0x65) || rd64(a->db + 0x80) != a->changes || w64_file_writes != a->writes) return;
    if (w64_file_asks == g_sql_asks) return;                /* not a file: nobody would count its other writers */
    a->type = rd32(out);
    if (a->type != 0 && a->type != 5) return;
    a->value = a->type ? rd64(out + 8) : 0;
    *sql_slot(a) = *a;
}
void w64_jit_hook_stats(uint64_t *hits, uint64_t *misses) { *hits = g_sql_hits; *misses = g_sql_misses; g_sql_hits = g_sql_misses = 0; }

/* ---- Silent sound channels ----
 * The game has some 200 submix voices of FAudio (its sound library), and FAudio mixes each of them a hundred times a second, also
 * when nothing plays in it: four locks, a pass over the samples per output, and clearing them again. Zeros add nothing to the
 * mix, so a voice whose input is all zero is skipped, unless it has something that goes on sounding after its input ended:
 * an effect, a filter, or a filter on an output.
 *   voice: +0x08 flags (8: filter), +0x10 count and +0x14 list of outputs (12 bytes each, flags first; 0x80: filter),
 *          +0x4c count of effects, +0x90 the lock of the outputs, +0xc8 count of samples, +0xd0 the samples (zero between passes) */
#include <SDL3/SDL_mutex.h>
static int32_t mix_submix(SeCpu *sc)
{
    uint64_t v = sc->r[1];
    static int off = -1;
    if (off < 0) off = getenv("W64_NO_SILENT_SKIP") != NULL;
    if (off || (rd32(v + 8) & 8) || rd32(v + 0x4c)) return 0;
    const uint64_t *s = (const uint64_t *)(uintptr_t)rd64(v + 0xd0);
    uint32_t n = rd32(v + 0xc8), i = 0;
    if (!s || (n & 1)) return 0;
    for (n /= 2; i + 8 <= n; i += 8)
        if (s[i] | s[i + 1] | s[i + 2] | s[i + 3] | s[i + 4] | s[i + 5] | s[i + 6] | s[i + 7]) return 0;
    for (; i < n; i++) if (s[i]) return 0;
    SDL_Mutex *m = (SDL_Mutex *)(uintptr_t)rd64(v + 0x90);
    uint32_t filters = 0;
    SDL_LockMutex(m);
    for (uint32_t k = 0, c = rd32(v + 0x10); k < c; k++) filters |= rd32(rd64(v + 0x14) + 12 * (uint64_t)k) & 0x80;
    SDL_UnlockMutex(m);
    return filters ? 0 : skip_function(sc, 0);
}

static const MewBuild *g_hooked;
/* For the log only: the per-frame function of the game's screens, so that a log says where the player was (gl_bridge.c). */
static const struct { uint64_t va; const char *name; } g_screens[] = {
    { 0x1401e5110, "house" }, { 0x1401facc0, "house cats" }, { 0x1402b1dc0, "fight" }, { 0x14038f3a0, "map" }, { 0x14079d370, "shop" },
    { 0x14034d130, "inventory" }, { 0x140829a00, "cutscene" }, { 0x14020d1c0, "interstitial" },
};
enum { SCREENS = sizeof g_screens / sizeof *g_screens };
static uint32_t g_screen_calls[SCREENS];
/* "house 300 fight 12": the calls since the last time; "other" where none ran (main menu, events, loading) */
void w64_screens(char *out, size_t cap)
{
    size_t n = 0;
    *out = 0;
    for (int i = 0; i < SCREENS; i++) {
        uint32_t k = __atomic_exchange_n(&g_screen_calls[i], 0, __ATOMIC_RELAXED);
        if (k && n < cap) n += (size_t)snprintf(out + n, cap - n, "%s%s %u", n ? " " : "", g_screens[i].name, k);
    }
    if (!n) snprintf(out, cap, "other");
}
static int32_t jit_entry_hook(SeCpu *sc, uint64_t va)
{
    if (va == g_hooked->find_child) return find_child(sc);
    if (va == g_hooked->mix_submix) return mix_submix(sc);
    if (va == g_hooked->sql_get) return sql_get(sc);
    if (va == g_hooked->sql_finalize) { sql_finalize(sc); return 0; }
    for (int i = 0; i < SCREENS; i++)
        if (va == g_screens[i].va) { __atomic_fetch_add(&g_screen_calls[i], 1, __ATOMIC_RELAXED); return 0; }
    return null_guard(sc, va);
}
/* before translating: the call of the hook is part of the translated code of these functions */
static void install_hooks(const MewBuild *build)
{
    w64_jit_clear_hooks();
    if (!build) return;
    g_hooked = build;
    w64_jit_set_entry_hook((void *)(uintptr_t)jit_entry_hook);
    if (build->find_child) w64_jit_hook_va(build->find_child);
    if (build->mix_submix) w64_jit_hook_va(build->mix_submix);
    if (build->sql_get && build->sql_finalize && build->sql_changes) {
        w64_jit_hook_va(build->sql_get);
        w64_jit_hook_va(build->sql_finalize);
    }
    if (build->make_sound) w64_jit_hook_va(build->make_sound);
    if (build->play_sound) w64_jit_hook_va(build->play_sound);
    if (build == &mew_stable) for (int i = 0; i < SCREENS; i++) w64_jit_hook_va(g_screens[i].va);
}

/* ---- malloc, free and realloc of the game's CRT, called straight from translated code ----
 * They only wrap HeapAlloc, HeapFree and HeapReAlloc. Going there takes two or three guest calls, a full register copy each way and
 * the import dispatch. Same heap, so blocks mix freely with HeapAlloc's. */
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
/* ---- The triangles of the game's drawings (tess_cache.c) ----
 * libtess2 in the game, with the arguments its compiler folded in: odd winding, polygons of three corners, two floats a point.
 *   tesselator: +0x00 mesh, +0x08 failed, +0x0c normal, +0x40 and +0x44 options, +0x48 winding, +0x70 next index,
 *               +0x78 points, +0x80 their indices, +0x88 count, +0x90 corners, +0x98 count of triangles, +0xa0 the allocator */
#include "tess_cache.h"
static const uint64_t k_tess_add = 0x140a73a80, k_tess_run = 0x140a73bb0, k_tess_delete = 0x140a733d0;
static SeNtFn64 g_tess_add, g_tess_run, g_tess_delete;
static int g_tess_check;
static inline void put64(uint64_t a, uint64_t v) { memcpy((void *)(uintptr_t)a, &v, 8); }
static inline void put32(uint64_t a, uint32_t v) { memcpy((void *)(uintptr_t)a, &v, 4); }
static __thread int t_tess_raw;             /* the next call is for the game's own function */
static uint64_t tess_call(SeCpu *sc, int raw, uint64_t va, uint64_t tess, uint64_t size, uint64_t points, uint64_t stride, uint64_t count, uint64_t normal)
{
    CPU *c = sc->execution_context ? (CPU *)sc->execution_context : w64_cpu();
    uint64_t rip = sc->rip, rsp = sc->r[4];
    sync_se_to_w64(c, sc);
    t_tess_raw = raw;
    uint64_t r = w64_call(c, va, 6, tess, size, points, stride, count, normal);
    t_tess_raw = 0;
    sync_w64_to_se(sc, c);
    sc->rip = rip; sc->r[4] = rsp;
    return r;
}
/* build the mesh after all: give the outlines to the game's own tessAddContour, as it would have got them */
static void tess_replay(SeCpu *sc)
{
    uint64_t tess = w64_tess_which(), keep[4] = { sc->r[1], sc->r[2], sc->r[8], sc->r[9] };
    size_t at[2] = { 0, 0 };
    int32_t n;
    for (const void *p; (p = w64_tess_contour(at, &n)) != NULL;) tess_call(sc, 1, k_tess_add, tess, 2, (uint64_t)(uintptr_t)p, 8, (uint32_t)n, 0);
    sc->r[1] = keep[0]; sc->r[2] = keep[1]; sc->r[8] = keep[2]; sc->r[9] = keep[3];
    w64_tess_drop();
}
static int32_t nat_tess_add(SeCpu *sc)
{
    if (t_tess_raw) { t_tess_raw = 0; return g_tess_add(sc); }
    uint64_t tess = sc->r[1];
    if (w64_tess_which() && w64_tess_which() != tess) tess_replay(sc);      /* two at a time: the game does not do that */
    if (rd64(tess) || !w64_tess_add(tess, (const void *)(uintptr_t)sc->r[8], (int32_t)rd32(sc->r[4] + 0x28))) {
        if (w64_tess_which()) tess_replay(sc);
        return g_tess_add(sc);
    }
    return nat_ret(sc);
}
static int32_t nat_tess_run(SeCpu *sc)
{
    if (t_tess_raw) { t_tess_raw = 0; return g_tess_run(sc); }
    uint64_t tess = sc->r[1], normal = rd64(sc->r[4] + 0x30), key[2];
    if (w64_tess_which() != tess) return g_tess_run(sc);
    int ours = !rd32(tess + 8);
    uint32_t params[5] = { rd32(tess + 0x40), rd32(tess + 0x44) };
    for (int i = 0; i < 3; i++) params[2 + i] = rd32((normal ? normal : tess + 0xc) + 4 * (uint64_t)i);
    w64_tess_key(key, params);
    int32_t nv = 0, ne = 0;
    const void *found = ours ? w64_tess_find(key, &nv, &ne) : NULL;
    if (found && !g_tess_check) {
        /* the game gives libtess2 a memory pool of its own: free and allocate as tessTesselate does */
        static const uint32_t out[3] = { 0x78, 0x90, 0x80 };
        uint64_t size[3] = { (uint64_t)nv * 8, (uint64_t)ne * 12, (uint64_t)nv * 4 }, got[3];
        for (int i = 0; i < 3; i++) if (rd64(tess + out[i])) {
            tess_call(sc, 0, rd64(tess + 0xb0), rd64(tess + 0xb8), rd64(tess + out[i]), 0, 0, 0, 0);
            put64(tess + out[i], 0);
        }
        for (int i = 0; i < 3; i++) got[i] = tess_call(sc, 0, rd64(tess + 0xa0), rd64(tess + 0xb8), size[i], 0, 0, 0, 0);
        if (got[0] && got[1] && got[2] && w64_tess_unpack(found, (float *)(uintptr_t)got[0], (int32_t *)(uintptr_t)got[2], (int32_t *)(uintptr_t)got[1])) {
            for (int i = 0; i < 3; i++) put64(tess + out[i], got[i]);
            put32(tess + 0x88, (uint32_t)nv); put32(tess + 0x98, (uint32_t)ne);
            for (int i = 0; i < 3; i++) put32(tess + 0xc + 4 * (uint64_t)i, params[2 + i]);
            put32(tess + 0x48, 0); put32(tess + 0x70, 0);
            w64_tess_drop();
            sc->r[0] = 1;
            return nat_ret(sc);
        }
        for (int i = 0; i < 3; i++) if (got[i]) tess_call(sc, 0, rd64(tess + 0xb0), rd64(tess + 0xb8), got[i], 0, 0, 0, 0);
    }
    tess_replay(sc);
    uint32_t done = (uint32_t)tess_call(sc, 1, k_tess_run, tess, 0, 0, 3, 2, normal);
    sc->r[0] = done;
    if (done != 1 || !ours) return nat_ret(sc);
    const float *xy = (const float *)(uintptr_t)rd64(tess + 0x78);
    const int32_t *index = (const int32_t *)(uintptr_t)rd64(tess + 0x80), *corners = (const int32_t *)(uintptr_t)rd64(tess + 0x90);
    int32_t verts = (int32_t)rd32(tess + 0x88), elems = (int32_t)rd32(tess + 0x98);
    if (found) {
        static uint64_t same, wrong;
        float *p = malloc((size_t)nv * 8 + 8);
        int32_t *q = malloc((size_t)nv * 4 + 4), *c = malloc((size_t)ne * 12 + 4);
        if (!w64_tess_unpack(found, p, q, c) || verts != nv || elems != ne || memcmp(xy, p, (size_t)nv * 8) || memcmp(index, q, (size_t)nv * 4) || memcmp(corners, c, (size_t)ne * 12))
            w64_log("[shapes] WRONG (%llu): %d points and %d triangles, remembered %d and %d", (unsigned long long)__atomic_add_fetch(&wrong, 1, __ATOMIC_RELAXED), verts, elems, nv, ne);
        else if (__atomic_add_fetch(&same, 1, __ATOMIC_RELAXED) % 5000 == 0) w64_log("[shapes] %llu the same", (unsigned long long)same);
        free(p); free(q); free(c);
    } else w64_tess_keep(key, xy, index, corners, verts, elems);
    return nat_ret(sc);
}
static int32_t nat_tess_delete(SeCpu *sc)
{
    if (w64_tess_which() == sc->r[1]) w64_tess_drop();
    return g_tess_delete(sc);
}
static void tess_install(void)
{
    if (mew_build != &mew_stable || !w64_tess_open(w64_userdir)) return;
    g_tess_check = getenv("W64_TESS_CHECK") != NULL;
    g_tess_add = (SeNtFn64)(uintptr_t)w64_jit_native(k_tess_add, nat_tess_add);
    g_tess_run = (SeNtFn64)(uintptr_t)w64_jit_native(k_tess_run, nat_tess_run);
    g_tess_delete = (SeNtFn64)(uintptr_t)w64_jit_native(k_tess_delete, nat_tess_delete);
    if (g_tess_add && g_tess_run && g_tess_delete) return;
    w64_log("[shapes] cannot be hooked");
    if (g_tess_add) w64_jit_native(k_tess_add, g_tess_add);
    if (g_tess_run) w64_jit_native(k_tess_run, g_tess_run);
    if (g_tess_delete) w64_jit_native(k_tess_delete, g_tess_delete);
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
static uint64_t native_va(int i) { return *(const uint64_t *)((const char *)mew_build + k_natives[i].va); }     /* 0: not found in this build */
/* before w64_jit_init: translated code calls these through the table, where install_natives puts the replacement */
/* ---- pictures of the drawings, unpacked by several threads (W64_NO_PIC_POOL=1: by one, as the game does) ----
 * A picture is unpacked (inflate, DXT5) when a drawing first needs it, or by a thread of the game that goes through all of
 * them after the start. The intro and a fight need many at once, and the thread that draws unpacked them one by one: the
 * picture stood still for 1.5 to 2.5 s. The function for one picture locks only that picture, since two threads of the game
 * run it already. Here three more take the ones a drawing waits for, before the game's own function goes through the list and
 * finds them done. In between they help that thread of the game (W64_NO_PIC_HELP=1: they do not), from the end of its list. */
enum { PIC_THREADS = 3, PIC_MAX = 2048 };
static const uint64_t k_pics = 0x140a24bb0, k_pic_one = 0x140a25f80, k_loader = 0x140a26850, k_mtx_lock = 0x140d1ba18, k_mtx_unlock = 0x140d1ba40;
static SeNtFn64 g_pics, g_loader;
static pthread_mutex_t g_pic_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_pic_go = PTHREAD_COND_INITIALIZER, g_pic_done = PTHREAD_COND_INITIALIZER;
static uint64_t g_pic_list[PIC_MAX];
static unsigned g_pic_n, g_pic_next, g_pic_busy;                /* all under g_pic_mu, also what follows */
static uint64_t g_bulk_tex;                                     /* the loader is at work on this one; pictures g_bulk_i - 1 down to 0 are left */
static uint32_t g_bulk_i, g_bulk_busy;
int w64_game_visible(void);                                     /* gl_bridge.c */
static int pic_take(uint64_t *e)                                /* with g_pic_mu held */
{
    if (g_pic_next >= g_pic_n) return 0;
    *e = g_pic_list[g_pic_next++];
    return 1;
}
/* helping comes after everything else the phone has to do, a picture a drawing waits for does not */
static void pic_nice(int n)
{
    static __thread int now;
    if (n != now && setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), n) == 0) now = n;
}
static void *pic_thread(void *arg)
{
    (void)arg;
    pthread_setname_np(pthread_self(), "pictures");
    CPU *c = w64_cpu();
    uint64_t e;
    pthread_mutex_lock(&g_pic_mu);
    for (;;) {
        if (pic_take(&e)) {
            g_pic_busy++;
            pthread_mutex_unlock(&g_pic_mu);
            pic_nice(0);
            w64_call(c, k_pic_one, 1, e);
            pthread_mutex_lock(&g_pic_mu);
            if (--g_pic_busy == 0 && g_pic_next >= g_pic_n) pthread_cond_broadcast(&g_pic_done);
        } else if (g_bulk_tex && g_bulk_i && !w64_game_visible()) {     /* until the first picture the game needs all cores itself */
            struct timespec t;
            clock_gettime(CLOCK_REALTIME, &t);
            t.tv_nsec += 100000000;
            if (t.tv_nsec >= 1000000000) { t.tv_sec++; t.tv_nsec -= 1000000000; }
            pthread_cond_timedwait(&g_pic_go, &g_pic_mu, &t);
        } else if (g_bulk_tex && g_bulk_i && !*(volatile uint8_t *)(uintptr_t)(g_bulk_tex + 0xe0)) {       /* 0xe0: the game is ending */
            e = rd64(g_bulk_tex + 0x100) + (uint64_t)--g_bulk_i * 0x60;
            g_bulk_busy++;
            pthread_mutex_unlock(&g_pic_mu);
            pic_nice(10);
            w64_call(c, k_pic_one, 1, e);
            pthread_mutex_lock(&g_pic_mu);
            if (--g_bulk_busy == 0) pthread_cond_broadcast(&g_pic_done);
        } else pthread_cond_wait(&g_pic_go, &g_pic_mu);
    }
    return NULL;
}
static void pic_threads_start(void)
{
    for (int i = 0; i < PIC_THREADS; i++) {
        pthread_t t;
        if (pthread_create(&t, NULL, pic_thread, NULL)) break;
        pthread_detach(t);
    }
}
static pthread_once_t g_pic_once = PTHREAD_ONCE_INIT;
static int pic_bigger(const void *a, const void *b)
{
    uint64_t x = rd64(*(const uint64_t *)a + 0x18), y = rd64(*(const uint64_t *)b + 0x18);
    uint32_t p = (rd32(x + 0x3a) & 0xffff) * (rd32(x + 0x3c) & 0xffff), q = (rd32(y + 0x3a) & 0xffff) * (rd32(y + 0x3c) & 0xffff);
    return (p < q) - (p > q);
}
static int32_t nat_pics(SeCpu *sc)
{
    static __thread int inside;
    uint64_t tex = sc->r[1];
    if (inside || *(volatile uint8_t *)(uintptr_t)(tex + 0x13c)) return g_pics(sc);       /* all of them are unpacked */
    uint64_t keep[3] = { sc->r[2], sc->r[8], sc->r[9] };
    inside = 1;
    if ((uint32_t)tess_call(sc, 0, k_mtx_lock, tex + 0x68, 0, 0, 0, 0, 0) == 0) {
        static uint64_t list[PIC_MAX];                          /* only the thread that draws comes here */
        unsigned n = 0;
        uint32_t all = rd32(tex + 0x10c);
        const uint8_t *want = (const uint8_t *)(uintptr_t)rd64(tex + 0x110);
        uint64_t entries = rd64(tex + 0x100);
        for (uint32_t i = 0; i < all && n < PIC_MAX; i++) {
            if (!want[i]) continue;
            uint64_t e = entries + (uint64_t)i * 0x60, src = rd64(e + 0x18);
            const volatile uint8_t *f = (const volatile uint8_t *)(uintptr_t)e;
            if (!src || f[5] || f[6] || f[7]) continue;
            unsigned k = 0;
            while (k < n && rd64(list[k] + 0x18) != src) k++;   /* two with the same source: one at a time */
            if (k == n) list[n++] = e;
        }
        if (n > 1) {
            pthread_once(&g_pic_once, pic_threads_start);
            uint64_t t0 = w64_now_ns(), e;
            qsort(list, n, sizeof *list, pic_bigger);
            pthread_mutex_lock(&g_pic_mu);
            memcpy(g_pic_list, list, n * sizeof *list);
            g_pic_n = n; g_pic_next = 0;
            pthread_cond_broadcast(&g_pic_go);
            while (pic_take(&e)) {
                pthread_mutex_unlock(&g_pic_mu);
                tess_call(sc, 0, k_pic_one, e, 0, 0, 0, 0, 0);
                pthread_mutex_lock(&g_pic_mu);
            }
            while (g_pic_busy) pthread_cond_wait(&g_pic_done, &g_pic_mu);
            pthread_mutex_unlock(&g_pic_mu);
            double ms = (double)(w64_now_ns() - t0) / 1e6;
            if (ms > 20) w64_log("[pics] %u at once in %.0f ms", n, ms);
        }
        tess_call(sc, 0, k_mtx_unlock, tex + 0x68, 0, 0, 0, 0, 0);
    }
    inside = 0;
    sc->r[1] = tex; sc->r[2] = keep[0]; sc->r[8] = keep[1]; sc->r[9] = keep[2];
    return g_pics(sc);
}
/* the game's thread that unpacks all pictures, one after the other */
static int32_t nat_loader(SeCpu *sc)
{
    static __thread int inside;
    if (inside) return g_loader(sc);
    uint64_t tex = sc->r[1], t0 = w64_now_ns();
    int help = 0;
    pthread_once(&g_pic_once, pic_threads_start);
    pthread_mutex_lock(&g_pic_mu);
    if (!g_bulk_tex) { help = 1; g_bulk_tex = tex; g_bulk_i = rd32(tex + 0xec); pthread_cond_broadcast(&g_pic_go); }
    pthread_mutex_unlock(&g_pic_mu);
    inside = 1;
    uint64_t r = tess_call(sc, 0, k_loader, tex, 0, 0, 0, 0, 0);
    inside = 0;
    if (help) {                                                 /* nobody may touch the list once the game's thread is gone */
        pthread_mutex_lock(&g_pic_mu);
        g_bulk_tex = 0;
        while (g_bulk_busy) pthread_cond_wait(&g_pic_done, &g_pic_mu);
        pthread_mutex_unlock(&g_pic_mu);
        w64_log("[pics] all %u in %.1f s", rd32(tex + 0xec), (double)(w64_now_ns() - t0) / 1e9);
    }
    sc->r[0] = r;
    return nat_ret(sc);
}
static void pics_install(void)
{
    if (mew_build != &mew_stable || getenv("W64_NO_PIC_POOL")) return;
    g_pics = (SeNtFn64)(uintptr_t)w64_jit_native(k_pics, nat_pics);
    if (!g_pics) w64_log("[pics] cannot be hooked");
    if (!g_pics || getenv("W64_NO_PIC_HELP")) return;
    g_loader = (SeNtFn64)(uintptr_t)w64_jit_native(k_loader, nat_loader);
}

/* ---- reading a PNG (png_fast.c): W64_NO_PNG=1 the game's own code, W64_PNG_CHECK=1 both, compared ---- */
static const uint64_t k_png_inflate = 0x140a84350, k_png_rows = 0x140a84660;
static SeNtFn64 g_png_inflate, g_png_rows;
static int g_png_check;
static uint64_t g_png_n, g_png_left, g_png_wrong;               /* done here, left to the game, not the same */
int mew_png_inflate(const uint8_t *in, size_t n, uint8_t *out, size_t cap, int header, size_t *used, size_t *made);
int mew_png_rows(uint8_t *raw, uint8_t *out, uint32_t w, uint32_t h, int n, int out_n);
static void png_say(const char *what, uint32_t r)
{
    uint64_t n = __atomic_add_fetch(&g_png_n, 1, __ATOMIC_RELAXED);
    if (r) { __atomic_fetch_add(&g_png_wrong, 1, __ATOMIC_RELAXED); w64_log("[png] %s: NOT the same (%u)", what, r); }
    if (n % 100 == 0) w64_log("[png] %llu checked, %llu left to the game, %llu wrong", (unsigned long long)n, (unsigned long long)g_png_left, (unsigned long long)g_png_wrong);
}
/* int stbi__parse_zlib(stbi__zbuf *a, int parse_header): at 0 the input, 8 its end, 0x20 the output, 0x28 its start, 0x30 its end */
static int32_t nat_png_inflate(SeCpu *sc)
{
    uint64_t a = sc->r[1], in = rd64(a), end = rd64(a + 8), out = rd64(a + 0x20), room = rd64(a + 0x30);
    size_t used, made;
    if (end <= in || room <= out || !mew_png_inflate((const uint8_t *)(uintptr_t)in, end - in, (uint8_t *)(uintptr_t)out, room - out, (int32_t)sc->r[2] != 0, &used, &made)) {
        __atomic_fetch_add(&g_png_left, 1, __ATOMIC_RELAXED);
        return g_png_inflate(sc);
    }
    if (g_png_check) {
        uint8_t *mine = malloc(made + 1);
        memcpy(mine, (void *)(uintptr_t)out, made);
        memset((void *)(uintptr_t)out, 0xA5, made);
        int32_t r = g_png_inflate(sc);
        png_say("inflate", (uint32_t)sc->r[0] != 1 ? 1 : rd64(a + 0x20) != out + made ? 2 : memcmp(mine, (void *)(uintptr_t)out, made) ? 3 : 0);
        free(mine);
        return r;
    }
    wr64(a, in + used);
    wr64(a + 0x20, out + made);
    sc->r[0] = 1;
    return nat_ret(sc);
}
/* int stbi__create_png_image_raw(stbi__png *a, stbi_uc *raw, stbi__uint32 raw_len, int out_n, stbi__uint32 x, stbi__uint32 y, int depth, int color):
 * makes a->out (0x18); a->s (0) starts with width, height, bytes a pixel */
static int32_t nat_png_rows(SeCpu *sc)
{
    uint64_t a = sc->r[1], raw = sc->r[2], sp = sc->r[4];
    uint32_t len = (uint32_t)sc->r[8], w = rd32(sp + 0x28), h = rd32(sp + 0x30), n = rd32(rd64(a) + 8), out_n = (uint32_t)sc->r[9];
    uint8_t *out = NULL, *copy = NULL;
    if (rd32(sp + 0x38) == 8 && w && h && w <= 1u << 24 && h <= 1u << 24 && n >= 1 && n <= 4 && (out_n == n || out_n == n + 1)
        && (uint64_t)w * h * out_n <= 0x7ffffff0 && ((uint64_t)w * n + 1) * h <= len) {
        if (g_png_check) { copy = malloc(len); memcpy(copy, (void *)(uintptr_t)raw, len); }
        out = w64_heap_alloc((size_t)w * h * out_n);
        if (out && !mew_png_rows(copy ? copy : (uint8_t *)(uintptr_t)raw, out, w, h, (int)n, (int)out_n)) { w64_heap_free(out); out = NULL; }
    }
    if (!out) { free(copy); __atomic_fetch_add(&g_png_left, 1, __ATOMIC_RELAXED); return g_png_rows(sc); }
    if (g_png_check) {
        int32_t r = g_png_rows(sc);
        png_say("rows", (uint32_t)sc->r[0] != 1 ? 1 : memcmp(out, (void *)(uintptr_t)rd64(a + 0x18), (size_t)w * h * out_n) ? 3 : 0);
        w64_heap_free(out); free(copy);
        return r;
    }
    wr64(a + 0x18, (uint64_t)(uintptr_t)out);
    sc->r[0] = 1;
    return nat_ret(sc);
}
static void png_install(void)
{
    if (mew_build != &mew_stable || getenv("W64_NO_PNG")) return;
    g_png_check = getenv("W64_PNG_CHECK") != NULL;
    g_png_inflate = (SeNtFn64)(uintptr_t)w64_jit_native(k_png_inflate, nat_png_inflate);
    if (g_png_inflate) g_png_rows = (SeNtFn64)(uintptr_t)w64_jit_native(k_png_rows, nat_png_rows);
    if (!g_png_rows) w64_log("[jit] PNG files are read by the game's own code");
}
static void announce_natives(void)
{
    if (!mew_build) return;
    for (int i = 0; i < NAT_COUNT; i++) if (native_va(i)) w64_jit_no_direct(native_va(i));
    if (mew_build == &mew_stable) { w64_jit_no_direct(k_tess_add); w64_jit_no_direct(k_tess_run); w64_jit_no_direct(k_tess_delete); w64_jit_no_direct(k_pics); w64_jit_no_direct(k_loader); w64_jit_no_direct(k_png_inflate); w64_jit_no_direct(k_png_rows); }
}
static void install_natives(void)
{
    if (!mew_build) return;
    if (getenv("W64_ALLOCLOG") || getenv("W64_NO_OVERRIDES")) return;       /* the allocation log hangs from HeapAlloc */
    int n = 0;
    for (int i = 0; i < NAT_COUNT; i++) {
        uint64_t va = native_va(i);
        if (!va || (k_natives[i].fn == nat_malloc && i != NAT_MALLOC && !g_guest_malloc)) continue;
        SeNtFn64 game = (SeNtFn64)(uintptr_t)w64_jit_native(va, k_natives[i].fn);
        if (i == NAT_MALLOC) g_guest_malloc = game;
        if (i == NAT_REALLOC) g_guest_realloc = game;
        if (game) n++;
    }
    if (n != NAT_COUNT) w64_log("[jit] %d of %d fast functions run on the host", n, NAT_COUNT);
    else w64_log("[jit] malloc, free, realloc, memcmp, memcpy and the string-map find run on the host");
}

/* Translate a whole Mewgenics.exe into <cache_dir>, before the first start (menu of the app). */
int mew_pretranslate(const uint8_t *exe, size_t len, const char *cache_dir, int threads,
                     int32_t (*progress)(void *, int32_t, int32_t), void *ctx)
{
    int found;
    install_hooks(mew_build_of(exe, len, &found));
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
    install_hooks(mew_build);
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
    tess_install();
    pics_install();
    png_install();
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
