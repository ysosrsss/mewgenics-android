/*
 * tess_cache.c - the triangles of the game's drawings, remembered between starts.
 *
 * While its atom spins, the game cuts every shape of its SWF files into triangles with libtess2 (Mikko Mononen, after the GLU
 * tesselator of SGI), some thirty threads at once: a quarter of all the work of that screen. The triangles depend only on the
 * outlines, so they are kept in <user>/shapes-1.bin and found again by a 128-bit hash of the outlines.
 * The game calls tessNewTess, tessAddContour for each outline, tessTesselate and tessDeleteTess, always in one thread for one
 * tesselator. The outlines are only written down when they are added; the mesh of libtess2 is built when the shape turns out
 * to be new, by giving them to the game's own code in the same order (w64_jit.c does the calls).
 * W64_NO_TESS_CACHE=1 switches it off; W64_TESS_CHECK=1 always runs the game's code, too, and compares.
 */
#include "w64.h"
#include "tess_cache.h"
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

static const char k_head[16] = "mewshapes 1\n\0\0\0";
typedef struct {
    uint64_t key[2];
    int32_t verts, elems;           /* a point has two floats and its number in the outlines, a triangle three corners */
    uint32_t bytes, sum;            /* length of the data; sum of everything before it and of the data */
} rec_t;                            /* followed by the data, padded to 8 bytes */
/* The data: a byte of flags (1: the points are stored, else each is the point of the outlines with its number), the points,
 * and then small numbers (see put_n): for each point the step from the number before, for each corner how far it is behind
 * the highest point so far. libtess2 numbers its points as the triangles use them, so nearly all of these fit a byte. */

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static const rec_t **g_slot;        /* open addressing by key[0]; the records in the mapped file and in g_new blocks */
static uint32_t g_mask, g_used;
static uint8_t *g_buf;              /* not written yet */
static size_t g_buf_n, g_buf_cap;
static int g_fd = -1, g_state;      /* 1: on */
static uint64_t g_hits, g_misses;
static const uint8_t *g_map;
static size_t g_map_n;
static size_t g_total;                  /* bytes of all records; the drawings of the game need 81 MB */
enum { TOTAL_MAX = 160 << 20 };

static uint32_t sum32(const void *p, size_t n, uint32_t h)
{
    const uint8_t *b = p;
    uint64_t x = h ^ 0x9E3779B97F4A7C15ull;
    for (; n >= 8; n -= 8, b += 8) { uint64_t v; memcpy(&v, b, 8); x = (x ^ v) * 0xD6E8FEB86659FD93ull; x ^= x >> 32; }
    for (; n; n--, b++) x = (x ^ *b) * 0xD6E8FEB86659FD93ull, x ^= x >> 32;
    return (uint32_t)x;
}
static size_t data_size(const rec_t *r) { return ((size_t)r->bytes + 7) & ~(size_t)7; }
static uint32_t rec_sum(const rec_t *r) { return sum32(r + 1, data_size(r), sum32(r, offsetof(rec_t, sum), 1)); }

static const rec_t **slot_of(const uint64_t key[2])
{
    uint32_t i = (uint32_t)key[0] & g_mask;
    while (g_slot[i] && (g_slot[i]->key[0] != key[0] || g_slot[i]->key[1] != key[1])) i = (i + 1) & g_mask;
    return &g_slot[i];
}
static int grow(uint32_t want)
{
    uint32_t cap = g_mask + 1;
    if (g_slot && (uint64_t)want * 2 < cap) return 1;
    uint32_t n = cap > 1024 ? cap : 1024;
    while ((uint64_t)want * 2 >= n) n *= 2;
    const rec_t **old = g_slot, **to = calloc(n, sizeof *to);
    if (!to) return 0;
    uint32_t old_n = old ? cap : 0;
    g_slot = to; g_mask = n - 1;
    for (uint32_t i = 0; i < old_n; i++) if (old[i]) *slot_of(old[i]->key) = old[i];
    free(old);
    return 1;
}

int w64_tess_open(const char *userdir)
{
    if (getenv("W64_NO_TESS_CACHE")) return 0;
    char fn[1200];
    const char *of = getenv("W64_JIT_OF");
    snprintf(fn, sizeof fn, "%s/shapes-1.bin", of ? of : userdir && *userdir ? userdir : ".");
    uint64_t t0 = w64_now_ns();
    g_fd = open(fn, O_RDWR | O_CREAT | O_CLOEXEC, 0666);
    struct stat st;
    if (g_fd < 0 || fstat(g_fd, &st) || !grow(1)) { w64_log("[shapes] %s: %s", fn, strerror(errno)); return 0; }
    size_t size = (size_t)st.st_size, at = sizeof k_head;
    const uint8_t *m = size > sizeof k_head ? mmap(NULL, size, PROT_READ, MAP_PRIVATE | MAP_POPULATE, g_fd, 0) : MAP_FAILED;
    if (m == MAP_FAILED || memcmp(m, k_head, sizeof k_head)) {
        if (ftruncate(g_fd, 0) || pwrite(g_fd, k_head, sizeof k_head, 0) != sizeof k_head) return 0;
        at = size = sizeof k_head;
        m = NULL;
    }
    while (size - at >= sizeof(rec_t)) {
        const rec_t *r = (const rec_t *)(m + at);
        if (r->verts < 0 || r->elems < 0 || r->verts > 1 << 24 || r->elems > 1 << 24 || r->bytes < 1 || r->bytes > 1 << 29) break;
        size_t n = sizeof *r + data_size(r);
        if (n > size - at || rec_sum(r) != r->sum || !grow(g_used + 1)) break;
        const rec_t **s = slot_of(r->key);
        if (!*s) { *s = r; g_used++; }
        at += n;
    }
    /* a start that was cut short while it wrote: what is after the last good record goes */
    if (at != size && ftruncate(g_fd, (off_t)at)) return 0;
    if (lseek(g_fd, (off_t)at, SEEK_SET) < 0) return 0;
    g_map = m; g_map_n = size; g_total = at;
    w64_log("[shapes] %u known, %.1f MB, read in %.0f ms", g_used, (double)at / 1e6, (double)(w64_now_ns() - t0) / 1e6);
    g_state = 1;
    return 1;
}

/* ---- the outlines of the tesselator this thread works on ---- */
static __thread struct { uint64_t tess; float *xy; int32_t *len; size_t n, cap, k, kcap; } t_in;      /* n points in k outlines */
uint64_t w64_tess_which(void) { return t_in.tess; }
void w64_tess_drop(void) { t_in.tess = 0; }         /* the points stay until the next one: w64_tess_keep looks at them */
int w64_tess_add(uint64_t tess, const void *points, int32_t count)
{
    if (!g_state) return 0;
    if (!t_in.tess) t_in.n = t_in.k = 0;
    size_t more = count > 0 ? (size_t)count : 0;
    if (t_in.n + more > t_in.cap) {
        size_t cap = (t_in.n + more) * 2 + 512;
        void *p = realloc(t_in.xy, cap * 8);
        if (!p) return 0;
        t_in.xy = p; t_in.cap = cap;
    }
    if (t_in.k == t_in.kcap) {
        size_t cap = t_in.kcap * 2 + 64;
        void *p = realloc(t_in.len, cap * 4);
        if (!p) return 0;
        t_in.len = p; t_in.kcap = cap;
    }
    if (more) memcpy(t_in.xy + 2 * t_in.n, points, more * 8);
    t_in.n += more;
    t_in.len[t_in.k++] = (int32_t)more;
    t_in.tess = tess;
    return 1;
}
/* the outlines one by one: at[] starts at 0; NULL after the last one */
const void *w64_tess_contour(size_t at[2], int32_t *count)
{
    if (at[0] >= t_in.k) return NULL;
    const void *p = t_in.xy + 2 * at[1];
    *count = t_in.len[at[0]++];
    at[1] += (size_t)*count;
    return p;
}
static uint64_t mix(uint64_t a, uint64_t b) { unsigned __int128 r = (unsigned __int128)a * b; return (uint64_t)r ^ (uint64_t)(r >> 64); }
void w64_tess_key(uint64_t key[2], const uint32_t params[5])
{
    uint64_t a = 0x243F6A8885A308D3ull ^ t_in.n, b = 0x13198A2E03707344ull ^ t_in.k, v;
#define EAT(x) do { v = (x); a = mix(a ^ v, 0x9E3779B97F4A7C15ull) + v; b = mix(b + v, 0xC2B2AE3D27D4EB4Full) ^ (b >> 7) ^ v << 1; } while (0)
    for (int i = 0; i < 5; i++) EAT(params[i]);
    for (size_t i = 0; i < t_in.k; i++) EAT((uint32_t)t_in.len[i]);
    for (size_t i = 0; i < t_in.n; i++) { uint64_t q; memcpy(&q, t_in.xy + 2 * i, 8); EAT(q); }
#undef EAT
    key[0] = mix(a ^ b >> 32, 0xD6E8FEB86659FD93ull); key[1] = mix(b ^ a >> 29, 0xA0761D6478BD642Full);
}

/* a small number: a byte up to 253, or 254 and two bytes, or 255 and four */
static inline uint8_t *put_n(uint8_t *d, uint32_t n)
{
    if (n < 254) { *d = (uint8_t)n; return d + 1; }
    if (n < 65536) { uint16_t w = (uint16_t)n; *d = 254; memcpy(d + 1, &w, 2); return d + 3; }
    *d = 255; memcpy(d + 1, &n, 4); return d + 5;
}
static inline const uint8_t *get_n(const uint8_t *d, uint32_t *n)
{
    if (__builtin_expect(*d < 254, 1)) { *n = *d; return d + 1; }
    if (*d == 254) { uint16_t w; memcpy(&w, d + 1, 2); *n = w; return d + 3; }
    memcpy(n, d + 1, 4); return d + 5;
}
const void *w64_tess_find(const uint64_t key[2], int32_t *verts, int32_t *elems)
{
    pthread_mutex_lock(&g_mu);
    const rec_t *e = *slot_of(key);
    if (e) g_hits++; else g_misses++;
    pthread_mutex_unlock(&g_mu);                    /* records never move or go away */
    if (e) { *verts = e->verts; *elems = e->elems; }
    return e;
}
/* 0: the record does not fit these outlines (never seen) */
int w64_tess_unpack(const void *rec, float *xy, int32_t *index, int32_t *corners)
{
    const rec_t *e = rec;
    const uint8_t *d = (const uint8_t *)(e + 1);
    size_t nv = (size_t)e->verts, nc = (size_t)e->elems * 3;
    int stored = *d++ & 1;
    if (stored) { memcpy(xy, d, nv * 8); d += nv * 8; }
    uint32_t n, at = 0, high = 0;
    for (size_t i = 0; i < nv; i++) {
        d = get_n(d, &n);
        at += (n >> 1) ^ (0u - (n & 1));
        index[i] = (int32_t)at;
        if (stored) continue;
        if (at >= t_in.n) return 0;
        memcpy(xy + 2 * i, t_in.xy + 2 * (size_t)at, 8);
    }
    for (size_t i = 0; i < nc; i++) {
        d = get_n(d, &n);
        corners[i] = (int32_t)(high - n);
        high += n == 0;
    }
    return 1;
}
void w64_tess_keep(const uint64_t key[2], const float *xy, const int32_t *index, const int32_t *corners, int32_t verts, int32_t elems)
{
    if (verts < 0 || elems < 0 || (verts && (!xy || !index)) || (elems && !corners)) return;
    size_t nv = (size_t)verts, nc = (size_t)elems * 3;
    int stored = 0;
    for (size_t i = 0; i < nv && !stored; i++) stored = index[i] < 0 || (size_t)index[i] >= t_in.n || memcmp(xy + 2 * i, t_in.xy + 2 * (size_t)index[i], 8);
    rec_t *r = calloc(1, sizeof *r + 1 + nv * 13 + nc * 5 + 8);
    if (!r) return;
    uint8_t *base = (uint8_t *)(r + 1), *d = base;
    *d++ = (uint8_t)stored;
    if (stored) { memcpy(d, xy, nv * 8); d += nv * 8; }
    uint32_t at = 0, high = 0;
    for (size_t i = 0; i < nv; i++) {
        uint32_t step = (uint32_t)index[i] - at;
        d = put_n(d, step << 1 ^ (0u - (step >> 31)));
        at = (uint32_t)index[i];
    }
    for (size_t i = 0; i < nc; i++) {
        if (corners[i] < 0 || (uint32_t)corners[i] > high) { free(r); return; }        /* not as described above: not kept */
        d = put_n(d, high - (uint32_t)corners[i]);
        high += (uint32_t)corners[i] == high;
    }
    *r = (rec_t){ { key[0], key[1] }, verts, elems, (uint32_t)(d - base), 0 };
    r->sum = rec_sum(r);
    size_t n = sizeof *r + data_size(r);
    rec_t *fit = realloc(r, n);
    if (fit) r = fit;
    pthread_mutex_lock(&g_mu);
    const rec_t **s = g_total + n <= TOTAL_MAX && grow(g_used + 1) ? slot_of(key) : NULL;
    if (s && !*s) {
        *s = r; g_used++; g_total += n;
        if (g_buf_n + n > g_buf_cap) {
            size_t cap = (g_buf_n + n) * 2 + (1u << 20);
            uint8_t *p = realloc(g_buf, cap);
            if (p) { g_buf = p; g_buf_cap = cap; }
        }
        if (g_buf_n + n <= g_buf_cap) { memcpy(g_buf + g_buf_n, r, n); g_buf_n += n; }
        r = NULL;
    }
    pthread_mutex_unlock(&g_mu);
    free(r);
}
/* now and then from the thread that draws */
void w64_tess_flush(void)
{
    if (!g_state) return;
    pthread_mutex_lock(&g_mu);
    uint8_t *p = g_buf;
    size_t n = g_buf_n;
    static uint64_t said;
    uint64_t hits = g_hits, misses = g_misses, all = hits + misses;
    g_buf = NULL; g_buf_n = g_buf_cap = 0;
    pthread_mutex_unlock(&g_mu);
    if (n) {
        ssize_t w = write(g_fd, p, n);
        if (w != (ssize_t)n) { w64_log("[shapes] cannot write: %s", w < 0 ? strerror(errno) : "disk full"); close(g_fd); g_fd = -1; }
    }
    free(p);
    static int quiet;
    if (all != said) quiet = 0;
    else if (++quiet == 3 && g_map) madvise((void *)(uintptr_t)g_map, g_map_n, MADV_DONTNEED);      /* the shapes are made: the file need not stay in memory */
    if (all != said) w64_log("[shapes] %llu found, %llu new", (unsigned long long)hits, (unsigned long long)misses);
    said = all;
}
