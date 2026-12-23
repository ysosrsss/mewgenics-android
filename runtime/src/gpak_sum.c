/*
 * gpak_sum.c - the game's checksum of resources.gpak, remembered between starts.
 *
 * At every start the game reads all 5 GB of resources.gpak in 64 KB pieces, takes the XXH3-128 of it and compares that with
 * the sum it was built with (only its achievements depend on the answer). Its loading screen waits for this, it competes with
 * the loading itself for the storage, and it pushes everything else out of the system's file cache.
 * Here the sum is taken once, on the host, and kept in <user>/gpak.sum together with what the system knows about the file:
 * its size and the times of the last change of its content and of the file itself. The last one moves with every write and
 * cannot be set back by a copying tool, so a changed file is always summed again and the game gets its true sum.
 * W64_NO_SUM_CACHE=1 takes the sum at every start.
 */
#include "w64.h"
#include "mew_build.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

void w64_add_override(uint64_t va, w64_fn fn, const char *name);

/* ---- XXH3, 128 bits, no seed, for input of more than 240 bytes (the format is by Yann Collet, xxhash.com) ---- */
static const uint8_t k_secret[192] = {
    0xb8, 0xfe, 0x6c, 0x39, 0x23, 0xa4, 0x4b, 0xbe, 0x7c, 0x01, 0x81, 0x2c, 0xf7, 0x21, 0xad, 0x1c,
    0xde, 0xd4, 0x6d, 0xe9, 0x83, 0x90, 0x97, 0xdb, 0x72, 0x40, 0xa4, 0xa4, 0xb7, 0xb3, 0x67, 0x1f,
    0xcb, 0x79, 0xe6, 0x4e, 0xcc, 0xc0, 0xe5, 0x78, 0x82, 0x5a, 0xd0, 0x7d, 0xcc, 0xff, 0x72, 0x21,
    0xb8, 0x08, 0x46, 0x74, 0xf7, 0x43, 0x24, 0x8e, 0xe0, 0x35, 0x90, 0xe6, 0x81, 0x3a, 0x26, 0x4c,
    0x3c, 0x28, 0x52, 0xbb, 0x91, 0xc3, 0x00, 0xcb, 0x88, 0xd0, 0x65, 0x8b, 0x1b, 0x53, 0x2e, 0xa3,
    0x71, 0x64, 0x48, 0x97, 0xa2, 0x0d, 0xf9, 0x4e, 0x38, 0x19, 0xef, 0x46, 0xa9, 0xde, 0xac, 0xd8,
    0xa8, 0xfa, 0x76, 0x3f, 0xe3, 0x9c, 0x34, 0x3f, 0xf9, 0xdc, 0xbb, 0xc7, 0xc7, 0x0b, 0x4f, 0x1d,
    0x8a, 0x51, 0xe0, 0x4b, 0xcd, 0xb4, 0x59, 0x31, 0xc8, 0x9f, 0x7e, 0xc9, 0xd9, 0x78, 0x73, 0x64,
    0xea, 0xc5, 0xac, 0x83, 0x34, 0xd3, 0xeb, 0xc3, 0xc5, 0x81, 0xa0, 0xff, 0xfa, 0x13, 0x63, 0xeb,
    0x17, 0x0d, 0xdd, 0x51, 0xb7, 0xf0, 0xda, 0x49, 0xd3, 0x16, 0x55, 0x26, 0x29, 0xd4, 0x68, 0x9e,
    0x2b, 0x16, 0xbe, 0x58, 0x7d, 0x47, 0xa1, 0xfc, 0x8f, 0xf8, 0xb8, 0xd1, 0x7a, 0xd0, 0x31, 0xce,
    0x45, 0xcb, 0x3a, 0x8f, 0x95, 0x16, 0x04, 0x28, 0xaf, 0xd7, 0xfb, 0xca, 0xbb, 0x4b, 0x40, 0x7e,
};
#define P32_1 0x9E3779B1u
#define P32_2 0x85EBCA77u
#define P32_3 0xC2B2AE3Du
#define P64_1 0x9E3779B185EBCA87ull
#define P64_2 0xC2B2AE3D27D4EB4Full
#define P64_3 0x165667B19E3779F9ull
#define P64_4 0x85EBCA77C2B2AE63ull
#define P64_5 0x27D4EB2F165667C5ull
enum { STRIPE = 64, BLOCK = 1024 };

static inline uint64_t r64(const uint8_t *p) { uint64_t v; memcpy(&v, p, 8); return v; }
static inline void stripe(uint64_t *restrict acc, const uint8_t *restrict in, const uint8_t *restrict key)
{
    for (int i = 0; i < 8; i++) {
        uint64_t v = r64(in + 8 * i), k = v ^ r64(key + 8 * i);
        acc[i ^ 1] += v;
        acc[i] += (k & 0xffffffffu) * (k >> 32);
    }
}
static void block(uint64_t *restrict acc, const uint8_t *restrict in)
{
    for (int s = 0; s < BLOCK / STRIPE; s++) stripe(acc, in + s * STRIPE, k_secret + 8 * s);
    for (int i = 0; i < 8; i++) acc[i] = (acc[i] ^ (acc[i] >> 47) ^ r64(k_secret + 128 + 8 * i)) * P32_1;
}
static uint64_t merge(const uint64_t *acc, const uint8_t *key, uint64_t h)
{
    for (int i = 0; i < 4; i++) {
        unsigned __int128 m = (unsigned __int128)(acc[2 * i] ^ r64(key + 16 * i)) * (acc[2 * i + 1] ^ r64(key + 16 * i + 8));
        h += (uint64_t)m ^ (uint64_t)(m >> 64);
    }
    h ^= h >> 37;
    h *= 0x165667919E3779F9ull;
    return h ^ (h >> 32);
}

/* The sum in the order it is written: big-endian, high half first. 0 when the file cannot be read or is too short. */
int w64_xxh3_128_file(int fd, uint8_t out[16])
{
    enum { CHUNK = 1 << 20 };
    uint64_t acc[8] = { P32_3, P64_1, P64_2, P64_3, P64_4, P32_2, P64_5, P32_1 }, len = 0;
    uint8_t *mem = malloc(STRIPE + CHUNK + BLOCK), *buf = mem + STRIPE;     /* before buf: the 64 bytes that came before it */
    size_t have = 0;
    if (!mem) return 0;
    for (;;) {
        ssize_t n = read(fd, buf + have, CHUNK + BLOCK - have);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) { free(mem); return 0; }
        if (!n) break;
        have += (size_t)n;
        len += (uint64_t)n;
        size_t at = 0;
        while (have - at > BLOCK) { block(acc, buf + at); at += BLOCK; }     /* the last block is kept even when it is full */
        if (at) { memmove(mem, buf + at - STRIPE, STRIPE + have - at); have -= at; }
    }
    if (len <= 240) { free(mem); return 0; }
    for (size_t s = 0; s < (have - 1) / STRIPE; s++) stripe(acc, buf + s * STRIPE, k_secret + 8 * s);
    stripe(acc, buf + have - STRIPE, k_secret + sizeof k_secret - STRIPE - 7);
    free(mem);
    uint64_t lo = merge(acc, k_secret + 11, len * P64_1), hi = merge(acc, k_secret + sizeof k_secret - STRIPE - 11, ~(len * P64_2));
    for (int i = 0; i < 8; i++) { out[i] = (uint8_t)(hi >> (56 - 8 * i)); out[8 + i] = (uint8_t)(lo >> (56 - 8 * i)); }
    return 1;
}

/* ---- the remembered sum ---- */
static void file_key(char *key, size_t max, const struct stat *st)
{
    snprintf(key, max, "1 %lld %lld.%09ld %lld.%09ld", (long long)st->st_size,
             (long long)st->st_mtim.tv_sec, (long)st->st_mtim.tv_nsec, (long long)st->st_ctim.tv_sec, (long)st->st_ctim.tv_nsec);
}
static int sum_load(const char *fn, const char *key, uint8_t sum[16])
{
    char b[300];
    FILE *f = fopen(fn, "r");
    if (!f) return 0;
    size_t n = fread(b, 1, sizeof b - 1, f), k = strlen(key);
    fclose(f);
    b[n] = 0;
    if (n != k + 34 || strncmp(b, key, k) || b[k] != ' ' || b[n - 1] != '\n') return 0;
    for (int i = 0; i < 16; i++) if (sscanf(b + k + 1 + 2 * i, "%2hhx", &sum[i]) != 1) return 0;
    return 1;
}
static void sum_save(const char *fn, const char *key, const uint8_t sum[16])
{
    char tmp[1200];
    snprintf(tmp, sizeof tmp, "%s.tmp", fn);
    FILE *f = fopen(tmp, "w");
    if (!f) return;
    int ok = fprintf(f, "%s ", key) > 0;
    for (int i = 0; i < 16; i++) ok = fprintf(f, "%02x", sum[i]) == 2 && ok;
    ok = fputc('\n', f) == '\n' && ok;
    ok = !fclose(f) && ok;
    if (!ok || rename(tmp, fn)) unlink(tmp);
}

/* std::string *f(std::string *out, const char *path): the sum in hex, an empty string if the file cannot be opened */
static uint64_t g_to_hex;       /* the game's own std::string *f(std::string *out, const uint8_t sum[16]) */
static void hle_file_sum(CPU *c)
{
    uint64_t out = A(0);
    char path[1024], key[200], fn[1100];
    uint8_t sum[16];
    struct stat st, after;
    w64_host_path(AS(1), path, sizeof path);
    int fd = open(path, O_RDONLY | O_CLOEXEC), ok = 0;
    if (fd >= 0 && !fstat(fd, &st)) {
        uint64_t t = w64_now_ns();
        int keep = !getenv("W64_NO_SUM_CACHE") && w64_userdir[0];
        file_key(key, sizeof key, &st);
        snprintf(fn, sizeof fn, "%s/gpak.sum", w64_userdir);
        ok = keep && sum_load(fn, key, sum);
        if (ok) w64_log("[sum] %s has not changed, its checksum is known", path);
        else if ((ok = w64_xxh3_128_file(fd, sum))) {
            w64_log("[sum] checksum of %s: %.1f s", path, (double)(w64_now_ns() - t) / 1e9);
            char now[200] = "";
            if (!fstat(fd, &after)) file_key(now, sizeof now, &after);
            if (keep && !strcmp(key, now)) sum_save(fn, key, sum);          /* not while something is writing to it */
        }
    }
    if (fd >= 0) close(fd);
    if (ok) {
        uint64_t a[2] = { out, (uint64_t)(uintptr_t)sum };
        w64_callv(c, g_to_hex, 2, a, 0);
    } else {
        wr64(out, 0); wr64(out + 8, 0); wr64(out + 16, 0); wr64(out + 24, 15);
    }
    RET(out);
}

void gpak_sum_init(void)
{
    /* its call of the function that writes the bytes as text */
    uint64_t call = mew_build->file_sum + 0x100;
    int32_t rel;
    if (!mew_build->file_sum || *(const uint8_t *)(uintptr_t)call != 0xe8) return;
    memcpy(&rel, (const void *)(uintptr_t)(call + 1), 4);
    g_to_hex = call + 5 + (uint64_t)(int64_t)rel;
    w64_add_override(mew_build->file_sum, hle_file_sum, "checksum of resources.gpak (XXH3)");
}
