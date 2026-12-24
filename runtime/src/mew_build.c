#include "mew_build.h"
#include <stddef.h>

const MewBuild *mew_build;

const MewBuild mew_stable = {
    .dxt5 = 0x140a24760, .tinfl = 0x140b8ff30, .file_sum = 0x140949f90, .filebuf_read = 0x140331e70,
    .make_sound = 0x14004eec0, .play_sound = 0x14095b770,
    .find_child = 0x14099a5a0, .sql_get = 0x140a0ed10, .sql_finalize = 0x140abf980, .sql_changes = 0x140abf590,
    .mix_submix = 0x140d88f20,
    .malloc = 0x140d6d1f8, .jmp_malloc = 0x140d4cb40, .realloc = 0x140d6d17c, .free = 0x140d6d140, .jmp_free = 0x140d4cb24,
    .strmap_find = 0x140124df0, .memcmp = 0x140dabee0, .memmove = 0x140dab860,
};

/* Butch Jobs, Steam build 27561992. Component IDs come from DeriveComponentWithBoilerplate RTTI. */
static const MewBuild butch_jobs = {
    .dxt5 = 0x140a455e0, .tinfl = 0x140bbc240, .make_sound = 0x14004f8d0, .play_sound = 0x14097ac50,
    .malloc = 0x140d99508, .jmp_malloc = 0x140d78e50, .realloc = 0x140d9948c, .free = 0x140d99450, .jmp_free = 0x140d78e34,
    .strmap_find = 0x14012a200, .memcmp = 0x140dd81f0, .memmove = 0x140dd7b70,
};

const MewBuild *mew_identify(uint64_t base, uint32_t size, uint32_t entry_rva, uint32_t timestamp)
{
    if (base != 0x140000000ull) return NULL;
    if (size == 22495232 && entry_rva == 0xd3e8ac) return &mew_stable;
#ifdef W64_LAZY_JIT
    if (size == 22749184 && entry_rva == 0xd6abbc && timestamp == 0x6b28a4d1) return &butch_jobs;
#endif
    return NULL;
}
