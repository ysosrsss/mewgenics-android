/* Only a matching executable may use these addresses. See GameImporter.knownBuild. */
#pragma once
#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint64_t dxt5, tinfl, file_sum, filebuf_read;           /* hle_libs.c, gpak_sum.c */
    uint64_t make_sound, play_sound;                       /* w64_jit.c, null guards */
    uint64_t find_child, sql_get, sql_finalize, sql_changes, mix_submix;    /* w64_jit.c, entry hooks */
    uint64_t malloc, jmp_malloc, realloc, free, jmp_free, strmap_find, memcmp, memmove;    /* w64_jit.c, install_natives */
} MewBuild;

extern const MewBuild mew_stable, *mew_build;       /* mew_build: the addresses in the loaded game, 0 where not known */
const MewBuild *mew_identify(uint64_t base, uint32_t size, uint32_t entry_rva, uint32_t timestamp);
/* The functions of MewBuild found by their bytes in a build nobody has listed; 0 where not sure. Returns how many. */
int mew_find_natives(const uint8_t *text, size_t len, uint64_t va, MewBuild *out);
/* Of a whole Mewgenics.exe: the listed addresses, else what mew_find_natives finds in it (*found: how many, -1 if listed). */
const MewBuild *mew_build_of(const uint8_t *exe, size_t len, int *found);
