/* Hot functions of Mewgenics (addresses of 1.1.21239; mew_build.c has those of each build) on the host; w64_jit.c (install_natives) calls them straight
 * from translated code. tools/mew_natives_test.c runs the game's own bytes on x86-64 against each of them.
 *
 * 0x140dabee0, memcmp (6077 call sites, ~1.5 % of the game thread): the CRT's returns exactly -1, 0 or 1, compares
 * bytes unsigned, and sets eax only (the upper half of rax is zero, also for -1). */
#include <stdint.h>
#include <string.h>

uint32_t mew_memcmp(const void *a, const void *b, size_t n)
{
    int r = memcmp(a, b, n);
    return r < 0 ? 0xFFFFFFFFu : r > 0;
}

/* 0x140124df0: find a std::string key in one of the game's flat hash maps.
 * 568 call sites, 4-6 % of the game thread in a fight (simpleperf on an AYN Thor, the Performance report on a Mali
 * phone): it scans control bytes 16 at a time with pcmpeqb/pmovmskb, which take several instructions each on ARM.
 *
 * The game's code (MSVC, x64):  iterator *find(map *this, iterator *ret, const std::string *key, uint64_t hash)
 *   map:      +0x00 control bytes, +0x08 slots (40 bytes: a std::string key and 8 bytes of value), +0x18 mask
 *   probing:  start at (hash >> 7) & mask, look for (hash & 0x7f) in 16 control bytes, then +16, +32, … (triangular);
 *             a group holding an empty byte (0x80) ends the search
 *   found:    ret[0] = control + i, ret[1] = slots + 40 * i;   not found: ret[0] = control + mask (ret[1] untouched)
 *   key:      equal size, and the same bytes (MSVC string: inline when its capacity at +0x18 is <= 15, else a pointer)
 */

static inline uint64_t ld64(const uint8_t *p) { uint64_t v; memcpy(&v, p, 8); return v; }
static inline const uint8_t *str_bytes(const uint8_t *s)
{
    return ld64(s + 0x18) > 15 ? (const uint8_t *)(uintptr_t)ld64(s) : s;
}

uint64_t *mew_strmap_find(const uint8_t *map, uint64_t *ret, const uint8_t *key, uint64_t hash)
{
    const uint8_t *ctrl = (const uint8_t *)(uintptr_t)ld64(map);
    const uint8_t *slots = (const uint8_t *)(uintptr_t)ld64(map + 8);
    uint64_t mask = ld64(map + 0x18), pos = (hash >> 7) & mask, step = 0;
    uint8_t h2 = (uint8_t)(hash & 0x7f);
    uint64_t ksize = ld64(key + 0x10);
    const uint8_t *kbytes = str_bytes(key);
    for (;;) {
        const uint8_t *g = ctrl + pos;
        uint32_t hit = 0, empty = 0;
        for (int i = 0; i < 16; i++) { hit |= (uint32_t)(g[i] == h2) << i; empty |= (uint32_t)(g[i] == 0x80) << i; }
        for (; hit; hit &= hit - 1) {
            uint64_t i = (pos + (uint64_t)__builtin_ctz(hit)) & mask;
            const uint8_t *s = slots + 40 * i;
            if (ld64(s + 0x10) != ksize) continue;
            if (ksize && memcmp(str_bytes(s), kbytes, ksize) != 0) continue;
            ret[0] = (uint64_t)(uintptr_t)(ctrl + i);
            ret[1] = (uint64_t)(uintptr_t)s;
            return ret;
        }
        if (empty) {
            ret[0] = (uint64_t)(uintptr_t)(ctrl + mask);
            return ret;
        }
        step += 16;
        pos = (pos + step) & mask;
    }
}

/* 0x14099a5a0: the node of a given name below a node of a movie clip (node *, std::string by value, bool below).
 * The game looks up the parts of its clips by name in every frame, and this is 10 % of the game thread at home: it copies the
 * name for every node on the way. Here only the search, when it is the plain one: depth first, a node before what is below it.
 *   node:  +0x00 vtable, whose first function returns the kind (1 and 2 have children), +0x48 name,
 *          +0xa8 capacity, +0xac count and +0xb0 the children: up to 4 in place, else a pointer to them
 * With below = 0 a name with dots is a path; that, and a kind that is not a constant, is left to the game (returns 0). */
static int node_kind(const uint8_t *node, uint32_t *kind)
{
    const uint8_t *f = (const uint8_t *)(uintptr_t)ld64((const uint8_t *)(uintptr_t)ld64(node));
    if (f[0] == 0xb8 && f[5] == 0xc3) { memcpy(kind, f + 1, 4); return 1; }         /* mov eax, kind; ret */
    if (f[0] == 0x33 && f[1] == 0xc0 && f[2] == 0xc3) { *kind = 0; return 1; }      /* xor eax, eax; ret */
    return 0;
}
static int find_below(const uint8_t *node, const uint8_t *name, uint64_t size, int depth, uint64_t *found)
{
    uint32_t cap, count, kind;
    memcpy(&cap, node + 0xa8, 4); memcpy(&count, node + 0xac, 4);
    const uint8_t *kids = cap > 4 ? (const uint8_t *)(uintptr_t)ld64(node + 0xb0) : node + 0xb0;
    if (depth > 100) return 0;
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t *kid = (const uint8_t *)(uintptr_t)ld64(kids + 8 * (uint64_t)i);
        if (!kid) continue;
        const uint8_t *n = (const uint8_t *)(uintptr_t)ld64(kid + 0x48);
        uint64_t k = 0;
        while (k < size && n[k] && n[k] == name[k]) k++;
        if (k == size && !n[k]) { *found = (uint64_t)(uintptr_t)kid; return 1; }
        if (!node_kind(kid, &kind)) return 0;
        if (kind != 1 && kind != 2) continue;
        if (!find_below(kid, name, size, depth + 1, found)) return 0;
        if (*found) return 1;
    }
    return 1;
}
int mew_find_child(const uint8_t *node, const uint8_t *str, int below, uint64_t *found)
{
    const uint8_t *name = str_bytes(str);
    uint64_t size = ld64(str + 0x10);
    *found = 0;
    if (!node || (!below && size && memchr(name, '.', size))) return 0;
    return find_below(node, name, size, 0, found);
}
