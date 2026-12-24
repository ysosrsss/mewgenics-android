/* Finds the game's hot functions by their bytes, without knowing the build (mew_find_natives):
 *   gcc -O1 -fsanitize=undefined,address -DW64_LAZY_JIT -Iruntime/src -o /tmp/find tools/mew_find_test.c runtime/src/mew_find.c runtime/src/mew_build.c
 *   /tmp/find ref/Mewgenics.exe ref/beta/Mewgenics.exe */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mew_build.h"

#define F(n) { #n, offsetof(MewBuild, n) }
static const struct { const char *name; size_t at; } fn[] = {
    F(malloc), F(jmp_malloc), F(realloc), F(free), F(jmp_free), F(strmap_find), F(memcmp), F(memmove), F(dxt5), F(tinfl), F(file_sum), F(filebuf_read), F(make_sound), F(play_sound),
    F(find_child), F(sql_get), F(sql_finalize), F(sql_changes), F(mix_submix) };
enum { N = sizeof fn / sizeof *fn };
static uint64_t get(const MewBuild *b, int i) { return *(const uint64_t *)((const char *)b + fn[i].at); }
static int bad;
static void check(int ok, const char *what, const char *who) { if (!ok) { bad++; printf("FAIL %s: %s\n", what, who); } }

int main(int argc, char **argv)
{
    for (int a = 1; a < argc; a++) {
        FILE *f = fopen(argv[a], "rb");
        if (!f) { perror(argv[a]); return 2; }
        fseek(f, 0, SEEK_END); size_t n = (size_t)ftell(f); rewind(f);
        uint8_t *d = malloc(n); if (fread(d, 1, n, f) != n) return 2; fclose(f);
        uint32_t pe, entry, size, stamp, va, rs, ra; uint16_t opt;
        memcpy(&pe, d + 0x3c, 4); memcpy(&opt, d + pe + 20, 2); memcpy(&stamp, d + pe + 8, 4);
        memcpy(&entry, d + pe + 40, 4); memcpy(&size, d + pe + 80, 4);
        const uint8_t *s = d + pe + 24 + opt;
        memcpy(&va, s + 12, 4); memcpy(&rs, s + 16, 4); memcpy(&ra, s + 20, 4);
        const MewBuild *known = mew_identify(0x140000000ull, size, entry, stamp);
        if (!known) { fprintf(stderr, "%s: not a build this knows\n", argv[a]); return 2; }
        const uint64_t base = 0x140000000ull + va;
        MewBuild got;

        check(mew_find_natives(d + ra, rs, base, &got) == N, "all found", argv[a]);
        for (int i = 0; i < N; i++) check(get(&got, i) == get(known, i), "same address as the table", fn[i].name);
        /* the whole file, as the app does it: listed, and with another size of the image, as another build */
        int found;
        check(mew_build_of(d, n, &found) == known && found == -1, "listed build", argv[a]);
        d[pe + 80 + 1] ^= 0x10;
        const MewBuild *other = mew_build_of(d, n, &found);
        check(other && other != known && found == N, "unknown build", argv[a]);
        for (int i = 0; other && i < N; i++) check(get(other, i) == get(known, i), "same address in the unknown build", fn[i].name);
        check(!mew_build_of(d, 5000, &found) && !found, "cut file", argv[a]);
        d[pe + 80 + 1] ^= 0x10;

        /* another build: everything 0x1f50 further on, as in the report of issue #5 */
        uint8_t *t = malloc(rs + 0x4000); memset(t, 0xcc, rs + 0x4000); memcpy(t + 0x1f50, d + ra, rs);
        check(mew_find_natives(t, rs + 0x4000, base, &got) == N, "all found when moved", argv[a]);
        for (int i = 0; i < N; i++) check(get(&got, i) == get(known, i) + 0x1f50, "moved address", fn[i].name);
        free(t);

        for (int i = 0; i < N; i++) {
            size_t o = (size_t)(get(known, i) - base);
            uint8_t *p = d + ra + o, keep = p[3];
            /* a function that is not the same code must not be taken for it */
            if (fn[i].at != offsetof(MewBuild, jmp_malloc)) {
                p[3] ^= 1;
                mew_find_natives(d + ra, rs, base, &got);
                check(get(&got, i) == 0, "changed function is left out", fn[i].name);
                p[3] = keep;
            }
        }
        /* two candidates: neither (a second copy of memcmp in the padding at the end) */
        t = malloc(rs + 0x1000); memset(t, 0xcc, rs + 0x1000); memcpy(t, d + ra, rs);
        memcpy(t + rs + 0x100, d + ra + (known->memcmp - base), 199);
        mew_find_natives(t, rs + 0x1000, base, &got);
        check(got.memcmp == 0 && got.memmove == known->memmove, "repeated function is left out", argv[a]);
        /* a thunk that jumps somewhere else is not malloc's */
        memcpy(t, d + ra, rs);
        t[known->jmp_malloc - base + 1] ^= 0x10;
        mew_find_natives(t, rs, base, &got);
        check(got.jmp_malloc == 0, "thunk to another function is left out", argv[a]);
        /* nothing readable past the end, nothing found in too little */
        check(mew_find_natives(t, 40, base, &got) == 0, "short text", argv[a]);
        free(t); free(d);
        printf("%s: checked\n", argv[a]);
    }
    printf(bad ? "%d FAILED\n" : "all right\n", bad);
    return bad != 0;
}
