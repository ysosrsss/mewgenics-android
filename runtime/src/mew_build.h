/* Only a matching executable may use these addresses. See GameImporter.knownBuild. */
#pragma once
#include <stdint.h>

typedef struct {
    uint64_t dxt5, tinfl;
    uint64_t make_sound, play_sound;                       /* w64_jit.c, null guards */
    uint64_t malloc, jmp_malloc, realloc, free, jmp_free, strmap_find, memcmp, memmove;    /* w64_jit.c, install_natives */
} MewBuild;

extern const MewBuild mew_stable, *mew_build;
const MewBuild *mew_identify(uint64_t base, uint32_t size, uint32_t entry_rva, uint32_t timestamp);
