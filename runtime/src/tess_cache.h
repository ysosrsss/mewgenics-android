/* tess_cache.c: the triangles of the game's drawings, remembered between starts */
#ifndef TESS_CACHE_H
#define TESS_CACHE_H
#include <stddef.h>
#include <stdint.h>
int  w64_tess_open(const char *userdir);                                        /* 1: on */
uint64_t w64_tess_which(void);                                                  /* the one this thread wrote down outlines for, or 0 */
void w64_tess_drop(void);
int  w64_tess_add(uint64_t tess, const void *points, int32_t count);
const void *w64_tess_contour(size_t at[2], int32_t *count);
void w64_tess_key(uint64_t key[2], const uint32_t params[5]);
const void *w64_tess_find(const uint64_t key[2], int32_t *verts, int32_t *elems);
int  w64_tess_unpack(const void *rec, float *xy, int32_t *index, int32_t *corners);
void w64_tess_keep(const uint64_t key[2], const float *xy, const int32_t *index, const int32_t *corners, int32_t verts, int32_t elems);
void w64_tess_flush(void);
#endif
