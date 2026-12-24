/* From MewDroid Duo 0.5.1; the two sound functions, file_sum, filebuf_read and mew_build_of are new here.
 * The functions of the game that run on the host (w64_jit.c, hle_libs.c), found by their code, for a Mewgenics.exe that
 * mew_identify does not list: another patch or beta. Without this such a build silently ran without any of them (issue #5).
 * A function counts only if all of its code is the same, leaving out the addresses that move between builds, and it is
 * there exactly once. */
#include "mew_build.h"
#include <string.h>

enum { MAX_SKIP = 51 };
/* where the address goes in MewBuild, bytes of code, the first four, FNV-1a of the code, 4-byte addresses to leave out */
static const struct { size_t at; uint32_t len, first; uint64_t hash; int nskip; uint16_t skip[MAX_SKIP]; } k_sig[] = {
    /* rows from tools/mew_signatures.py */
    { offsetof(MewBuild, malloc), 94, 0x83485340, 0x27d3c4bba544a5a3ull, 5, { 30, 42, 53, 64, 76 } },
    { offsetof(MewBuild, realloc), 122, 0x245c8948, 0xad52e90783f88bb4ull, 7, { 25, 37, 50, 74, 86, 97, 111 } },
    { offsetof(MewBuild, free), 60, 0x74c98548, 0x12d07ef3cb94656cull, 5, { 18, 24, 34, 41, 48 } },
    { offsetof(MewBuild, strmap_find), 400, 0x245c8948, 0x855bbd4d9e0b08e0ull, 2, { 76, 228 } },
    { offsetof(MewBuild, memcmp), 199, 0x49d12b48, 0x081943fc683dbb91ull, 0, { 0 } },
    { offsetof(MewBuild, memmove), 1645, 0x4cc18b48, 0x0b544196cf4b24acull, 10, { 6, 36, 339, 370, 377, 619, 923,
      1099, 1106, 1295 } },
    { offsetof(MewBuild, dxt5), 458, 0x0fc98545, 0xabf2793c75ac21b8ull, 2, { 234, 330 } },
    { offsetof(MewBuild, tinfl), 5896, 0x244c894c, 0x0bb892eda2554c99ull, 51, { 245, 252, 259, 620, 664, 684, 708,
      787, 857, 967, 1033, 1079, 1106, 1111, 1144, 1798, 1805, 1812, 1993, 2169, 2186, 2194, 2202, 2870, 2918, 2929,
      2938, 2947, 2969, 3191, 3298, 3350, 3427, 3462, 3509, 3527, 3540, 3583, 3604, 3624, 3637, 3668, 3681, 3690,
      3720, 3791, 3799, 3878, 3898, 4612, 4620 } },
    /* only seen in 1.1.21239 */
    { offsetof(MewBuild, file_sum), 318, 0x245c8948, 0x168869dec3685129ull, 10, { 17, 36, 43, 95, 142, 180, 204, 219,
      257, 265 } },
    { offsetof(MewBuild, filebuf_read), 437, 0x41555340, 0xc6e31a22271e6380ull, 4, { 106, 231, 358, 405 } },
    { offsetof(MewBuild, make_sound), 590, 0x245c8948, 0x0e1b611b00ea1eadull, 16, { 43, 48, 81, 87, 96, 185, 217, 312,
      355, 388, 467, 483, 495, 511, 538, 551 } },
    { offsetof(MewBuild, play_sound), 984, 0x48c48b48, 0x2032a352f4a2a3d2ull, 25, { 67, 128, 149, 183, 219, 254, 267,
      291, 296, 312, 323, 371, 406, 419, 443, 448, 495, 552, 632, 661, 678, 831, 914, 925, 980 } },
    { offsetof(MewBuild, find_child), 744, 0x245c8948, 0x299543ae1ebeed68ull, 14, { 78, 120, 192, 246, 317, 339,
      372, 443, 465, 609, 658, 707, 726, 739 } },
    { offsetof(MewBuild, sql_get), 478, 0x2444894c, 0x20d141372106d5efull, 13, { 55, 86, 226, 250, 260, 278, 296,
      306, 373, 430, 439, 467, 473 } },
    { offsetof(MewBuild, sql_finalize), 271, 0x245c8948, 0x1252a72de4ea600eull, 12, { 54, 64, 71, 84, 96, 106,
      147, 168, 197, 207, 234, 244 } },
    { offsetof(MewBuild, sql_changes), 12, 0x80910148, 0x99c993ef3e6498f4ull, 0, { 0 } },
    { offsetof(MewBuild, mix_submix), 694, 0x56555340, 0x5b246f4fe600b6e6ull, 14, { 32, 224, 242, 277, 316, 328, 340,
      361, 383, 404, 601, 642, 654, 679 } },
};

static uint64_t code_hash(const uint8_t *p, uint32_t len, const uint16_t *skip, int nskip)
{
    uint64_t h = 0xcbf29ce484222325ull;
    int k = 0;
    for (uint32_t i = 0; i < len; i++) {
        if (k < nskip && i == skip[k]) { k++; i += 3; continue; }
        h = (h ^ p[i]) * 0x100000001b3ull;
    }
    return h;
}

/* target of the 5-byte jump at text + i */
static uint64_t jmp_target(const uint8_t *text, size_t i, uint64_t va)
{
    int32_t rel;
    memcpy(&rel, text + i + 1, 4);
    return va + i + 5 + (uint64_t)(int64_t)rel;
}

int mew_find_natives(const uint8_t *text, size_t len, uint64_t va, MewBuild *out)
{
    enum { NSIG = sizeof k_sig / sizeof *k_sig };
    static const uint8_t pad[3] = { 0xcc, 0xcc, 0xcc };
    /* jmp_free: mov dword [rsp+16], 0; mov eax, [rsp+16]; jmp free */
    static const uint8_t before_free[12] = { 0xc7, 0x44, 0x24, 0x10, 0, 0, 0, 0, 0x8b, 0x44, 0x24, 0x10 };
    uint64_t at[NSIG] = { 0 }, jm = 0, jf = 0;
    int seen[NSIG] = { 0 }, njm = 0, njf = 0, n = 0;
    memset(out, 0, sizeof *out);
    for (size_t i = 0; i + 4 <= len; i++) {
        uint32_t w;
        memcpy(&w, text + i, 4);
        for (int k = 0; k < NSIG; k++)
            if (w == k_sig[k].first && k_sig[k].len <= len - i
                && code_hash(text + i, k_sig[k].len, k_sig[k].skip, k_sig[k].nskip) == k_sig[k].hash) { at[k] = va + i; seen[k]++; }
    }
    for (int k = 0; k < NSIG; k++) if (seen[k] == 1) { memcpy((char *)out + k_sig[k].at, &at[k], 8); n++; }
    for (size_t i = 12; i + 8 <= len; i++) {
        if (text[i] != 0xe9 || memcmp(text + i + 5, pad, 3)) continue;
        uint64_t to = jmp_target(text, i, va);
        if (out->malloc && to == out->malloc && !memcmp(text + i - 3, pad, 3)) { jm = va + i; njm++; }
        if (out->free && to == out->free && !memcmp(text + i - 12, before_free, 12)) { jf = va + i - 12; njf++; }
    }
    if (njm == 1) { out->jmp_malloc = jm; n++; }
    if (njf == 1) { out->jmp_free = jf; n++; }
    return n;
}

const MewBuild *mew_build_of(const uint8_t *exe, size_t len, int *found)
{
    static MewBuild b;
    uint32_t pe, entry, size, timestamp, vsz, va, rsz, raw;
    uint16_t nsec, optsz;
    uint64_t base;
    *found = 0;
    if (len < 4096) return NULL;
    memcpy(&pe, exe + 0x3c, 4);
    if (pe > 3000) return NULL;
    memcpy(&nsec, exe + pe + 6, 2);
    memcpy(&timestamp, exe + pe + 8, 4);
    memcpy(&optsz, exe + pe + 20, 2);
    memcpy(&entry, exe + pe + 24 + 16, 4);
    memcpy(&base, exe + pe + 24 + 24, 8);
    memcpy(&size, exe + pe + 24 + 56, 4);
    const MewBuild *known = mew_identify(base, size, entry, timestamp);
    if (known) { *found = -1; return known; }
    size_t s = (size_t)pe + 24 + optsz;                 /* the first section: .text */
    if (!nsec || s + 40 > len) return NULL;
    memcpy(&vsz, exe + s + 8, 4);
    memcpy(&va, exe + s + 12, 4);
    memcpy(&rsz, exe + s + 16, 4);
    memcpy(&raw, exe + s + 20, 4);
    size_t n = rsz < vsz || !vsz ? rsz : vsz;
    if (raw > len || n > len - raw) return NULL;
    *found = mew_find_natives(exe + raw, n, base + va, &b);
    return *found ? &b : NULL;
}
