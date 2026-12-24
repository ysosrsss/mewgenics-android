/* The game's own functions (run as x86-64 code on the PC) against runtime/src/mew_natives.c, on random inputs:
 *   gcc -O1 -fsanitize=undefined -DW64_LAZY_JIT -Iruntime/src -o /tmp/natives tools/mew_natives_test.c runtime/src/mew_natives.c runtime/src/mew_build.c
 *   /tmp/natives ref/Mewgenics.exe
 * Maps the executable's sections at their addresses (base 0x140000000), so x86-64 Linux only. */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include "mew_build.h"

uint64_t *mew_strmap_find(const uint8_t *map, uint64_t *ret, const uint8_t *key, uint64_t hash);
uint32_t mew_memcmp(const void *a, const void *b, size_t n);
int mew_find_child(const uint8_t *node, const uint8_t *str, int below, uint64_t *found);
typedef uint64_t (__attribute__((ms_abi)) *guest_memcmp)(const void *, const void *, size_t);
typedef uint64_t (__attribute__((ms_abi)) *guest_memmove)(void *, const void *, size_t);
typedef uint64_t (__attribute__((ms_abi)) *guest_child)(const uint8_t *, uint8_t *, uint64_t);
typedef uint64_t *(__attribute__((ms_abi)) *guest_find)(const uint8_t *, uint64_t *, const uint8_t *, uint64_t);

static int map_exe(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    uint8_t *d = malloc((size_t)n);
    rewind(f);
    if (fread(d, 1, (size_t)n, f) != (size_t)n) return -1;
    fclose(f);
    uint32_t pe; memcpy(&pe, d + 0x3c, 4);
    uint16_t ns, opt; memcpy(&ns, d + pe + 6, 2); memcpy(&opt, d + pe + 20, 2);
    uint32_t size; memcpy(&size, d + pe + 24 + 56, 4);
    uint32_t entry, stamp; memcpy(&entry, d + pe + 24 + 16, 4); memcpy(&stamp, d + pe + 8, 4);
    mew_build = mew_identify(0x140000000ull, size, entry, stamp);
    if (!mew_build) { fprintf(stderr, "not a build this knows\n"); return -1; }
    uint8_t *base = mmap((void *)0x140000000ull, size, PROT_READ | PROT_WRITE | PROT_EXEC,
                         MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (base != (void *)0x140000000ull) return -1;
    for (int i = 0; i < ns; i++) {
        const uint8_t *s = d + pe + 24 + opt + 40 * i;
        uint32_t vs, va, rs, ra;
        memcpy(&vs, s + 8, 4); memcpy(&va, s + 12, 4); memcpy(&rs, s + 16, 4); memcpy(&ra, s + 20, 4);
        memcpy(base + va, d + ra, rs < vs ? rs : vs);
    }
    return 0;
}

static uint64_t rng = 88172645463325252ull;
static uint64_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return rng; }

/* an MSVC std::string of `len` bytes, all from `alphabet` */
static void make_str(uint8_t *s, size_t len, const char *alphabet)
{
    memset(s, 0, 32);
    uint64_t cap = len > 15 ? len : 15;
    uint8_t *b = s;
    if (len > 15) { b = calloc(1, len + 1); uint64_t p = (uint64_t)(uintptr_t)b; memcpy(s, &p, 8); }
    for (size_t i = 0; i < len; i++) b[i] = (uint8_t)alphabet[rnd() % strlen(alphabet)];
    memcpy(s + 0x10, &len, 8);
    memcpy(s + 0x18, &cap, 8);
}

/* find_child: random clips. The kinds come from functions like those of the game's node classes. Names of up to 15 bytes: the game
 * would allocate for longer ones, and there is no heap here. */
static uint8_t g_kind_code[4][8];
static uint64_t g_kind_vt[4];
static uint8_t *make_node(int depth, uint8_t **all, int *n)
{
    static char names[64][16];
    uint8_t *o = calloc(1, 0xb0 + 4 * 8);
    int kind = (int)(rnd() % 4), cnt = (kind == 1 || kind == 2 || !depth) && depth < 6 ? (int)(rnd() % 7) : 0;
    if (!depth) cnt = 1 + (int)(rnd() % 9);
    uint64_t vt = (uint64_t)(uintptr_t)&g_kind_vt[kind];
    char *nm = names[rnd() % 64];
    if (!*nm && rnd() % 16) for (size_t k = 0, l = rnd() % 12; k < l; k++) nm[k] = "ab"[rnd() % 2];
    uint64_t np = (uint64_t)(uintptr_t)nm;
    memcpy(o, &vt, 8); memcpy(o + 0x48, &np, 8);
    uint32_t cap = cnt > 4 ? (uint32_t)cnt + (uint32_t)(rnd() % 3) : 4, c32 = (uint32_t)cnt;
    memcpy(o + 0xa8, &cap, 4); memcpy(o + 0xac, &c32, 4);
    uint8_t *kids = o + 0xb0;
    if (cap > 4) { kids = calloc(cap, 8); uint64_t kp = (uint64_t)(uintptr_t)kids; memcpy(o + 0xb0, &kp, 8); }
    all[(*n)++ & 4095] = o;
    for (int i = 0; i < cnt; i++) {
        uint64_t q = rnd() % 12 && *n < 4000 ? (uint64_t)(uintptr_t)make_node(depth + 1, all, n) : 0;
        memcpy(kids + 8 * i, &q, 8);
    }
    return o;
}
static long test_children(void)
{
    static const uint32_t kinds[4] = { 0, 1, 2, 16 };
    static uint8_t *all[4096];
    uint8_t *code = mmap(NULL, 4096, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    memset(g_kind_code, 0xcc, sizeof g_kind_code);
    for (int k = 0; k < 4; k++) {
        uint8_t *f = g_kind_code[k];
        if (k) { f[0] = 0xb8; memcpy(f + 1, &kinds[k], 4); f[5] = 0xc3; } else { f[0] = 0x33; f[1] = 0xc0; f[2] = 0xc3; }
        g_kind_vt[k] = (uint64_t)(uintptr_t)code + 8 * (uint64_t)k;
    }
    memcpy(code, g_kind_code, sizeof g_kind_code);
    guest_child game = (guest_child)(uintptr_t)mew_build->find_child;
    long tests = 0, found = 0, bad = 0, left = 0;
    for (int t = 0; t < 3000; t++) {
        int n = 0;
        uint8_t *root = make_node(0, all, &n);
        for (int k = 0; k < 60; k++) {
            uint8_t a[32], b[32];
            make_str(a, rnd() % 12, "ab");
            memcpy(b, a, 32);
            int below = (int)(rnd() % 2);
            uint64_t h = 0, g;
            if (!mew_find_child(root, b, below, &h)) { left++; continue; }
            g = game(root, a, (uint64_t)below);
            tests++; found += g != 0;
            if (g != h && bad++ < 5) fprintf(stderr, "find_child differs: game %#llx host %#llx\n", (unsigned long long)g, (unsigned long long)h);
        }
    }
    uint8_t dots[32]; uint64_t h;
    make_str(dots, 6, ".");
    bad += mew_find_child(make_node(0, all, &(int){ 0 }), dots, 0, &h) != 0;        /* a path is the game's business */
    printf("find_child: %ld searches (%ld found, %ld left to the game), %ld different\n", tests, found, left, bad);
    return bad;
}

int main(int argc, char **argv)
{
    if (argc < 2 || map_exe(argv[1]) != 0) { fprintf(stderr, "usage: %s Mewgenics.exe\n", argv[0]); return 2; }
    guest_find game = (guest_find)(uintptr_t)mew_build->strmap_find;
    long tests = 0, bad = 0, found = 0;
    for (int t = 0; t < 4000; t++) {
        uint64_t mask = (16ull << (rnd() % 6)) - 1;               /* 16 .. 512 slots */
        uint8_t *ctrl = malloc(mask + 1 + 16);
        uint8_t *slots = calloc(mask + 1, 40);
        int fill = (int)(rnd() % 100);
        for (uint64_t i = 0; i <= mask; i++) {
            int r = (int)(rnd() % 100);
            ctrl[i] = r < fill ? (uint8_t)(rnd() % 4) : r < fill + 5 ? 0xFE : 0x80;   /* few hash values: many clashes */
            if (ctrl[i] < 0x80) make_str(slots + 40 * i, rnd() % 3 ? rnd() % 6 : 14 + rnd() % 6, "ab");
        }
        ctrl[rnd() % (mask + 1)] = 0x80;                            /* at least one empty: the search ends */
        for (int i = 0; i < 16; i++) ctrl[mask + 1 + i] = ctrl[i & mask];
        uint8_t map[32] = { 0 };
        uint64_t p = (uint64_t)(uintptr_t)ctrl, q = (uint64_t)(uintptr_t)slots;
        memcpy(map, &p, 8); memcpy(map + 8, &q, 8); memcpy(map + 0x18, &mask, 8);
        for (int k = 0; k < 40; k++) {
            uint8_t key[32];
            uint64_t i = rnd() % (mask + 1);
            if (ctrl[i] < 0x80 && rnd() % 2) memcpy(key, slots + 40 * i, 32);   /* a key that is there (shares the bytes) */
            else make_str(key, rnd() % 3 ? rnd() % 6 : 14 + rnd() % 6, "ab");
            uint64_t hash = (rnd() << 7) | (rnd() % 4);
            uint64_t a[2] = { 0x1111, 0x2222 }, b[2] = { 0x1111, 0x2222 };
            uint64_t *ra = game(map, a, key, hash), *rb = mew_strmap_find(map, b, key, hash);
            tests++;
            found += a[1] != 0x2222;
            if (ra != a || rb != b || a[0] != b[0] || a[1] != b[1]) {
                if (bad++ < 5) fprintf(stderr, "differs: mask %llu hash %#llx game %#llx %#llx host %#llx %#llx\n",
                                       (unsigned long long)mask, (unsigned long long)hash, (unsigned long long)a[0],
                                       (unsigned long long)a[1], (unsigned long long)b[0], (unsigned long long)b[1]);
            }
        }
    }
    printf("find: %ld searches (%ld found), %ld different\n", tests, found, bad);
    /* memcmp: every length up to 80 and offset, equal buffers and one differing byte anywhere, either way */
    guest_memcmp gmem = (guest_memcmp)(uintptr_t)mew_build->memcmp;
    long mt = 0, mbad = 0;
    static uint8_t x[160], y[160];
    for (int t = 0; t < 400000; t++) {
        size_t n = rnd() % 81, oa = rnd() % 16, ob = rnd() % 16;
        for (size_t i = 0; i < n; i++) x[oa + i] = y[ob + i] = (uint8_t)rnd();
        if (n && rnd() % 4) { size_t k = rnd() % n; y[ob + k] = (uint8_t)rnd(); if (rnd() % 2) x[oa + k] = 0xFF - y[ob + k]; }
        uint64_t g = gmem(x + oa, y + ob, n), h = mew_memcmp(x + oa, y + ob, n);
        mt++;
        if (g != h && mbad++ < 5) fprintf(stderr, "memcmp differs: n %zu game %#llx host %#llx\n", n, (unsigned long long)g, (unsigned long long)h);
    }
    printf("memcmp: %ld comparisons, %ld different\n", mt, mbad);
    /* memmove: overlapping both ways, with the bytes around it */
    guest_memmove gmov = (guest_memmove)(uintptr_t)mew_build->memmove;
    long vt = 0, vbad = 0;
    static uint8_t p[4096], q[4096];
    for (int t = 0; t < 200000; t++) {
        size_t n = rnd() % 4 ? rnd() % 300 : rnd() % 1800, from = rnd() % 2000, to = rnd() % 2 ? from + rnd() % 64 : rnd() % 2000;
        for (size_t i = 0; i < 32; i++) p[rnd() % sizeof p] = (uint8_t)rnd();
        memcpy(q, p, sizeof p);
        uint64_t g = gmov(p + to, p + from, n);
        memmove(q + to, q + from, n);
        vt++;
        if ((g != (uint64_t)(uintptr_t)(p + to) || memcmp(p, q, sizeof p)) && vbad++ < 5) fprintf(stderr, "memmove differs: n %zu from %zu to %zu\n", n, from, to);
    }
    printf("memmove: %ld moves, %ld different\n", vt, vbad);
    return bad != 0 || mbad != 0 || vbad != 0 || test_children() != 0;
}
