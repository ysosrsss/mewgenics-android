/* The two slow parts of reading a PNG (the game has stb_image): inflate and undoing the row filters.
 *
 * Going into a fight the game reads some dozen PNG files in the thread that draws, and the picture stands still for it; on a
 * OnePlus 12 about 0.3 of 0.8 s were these two, byte by byte in translated code. The zlib of the system and a few vector
 * operations give the same bytes. Whatever is not plain (a damaged file, other depths than 8 bits, a buffer that would have to
 * grow) is left to the game's own code; w64_jit.c hangs both in and compares them with the game's result on W64_PNG_CHECK=1. */
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#ifndef PNG_NO_ZLIB
#include <zlib.h>

/* 1: all of it unpacked, *used bytes read and *made written */
int mew_png_inflate(const uint8_t *in, size_t n, uint8_t *out, size_t cap, int header, size_t *used, size_t *made)
{
    size_t skip = 0;
    if (header) {                               /* what stb_image asks of it; the checksum at the end it does not look at */
        if (n < 3 || (in[0] * 256 + in[1]) % 31 || (in[1] & 32) || (in[0] & 15) != 8) return 0;
        skip = 2;
    }
    if (n - skip > 0x7fffffff || cap > 0x7fffffff) return 0;
    z_stream z;
    memset(&z, 0, sizeof z);
    if (inflateInit2(&z, -15) != Z_OK) return 0;
    z.next_in = (Bytef *)(uintptr_t)(in + skip); z.avail_in = (uInt)(n - skip);
    z.next_out = out; z.avail_out = (uInt)cap;
    int r = inflate(&z, Z_FINISH);
    *used = n - z.avail_in; *made = cap - z.avail_out;
    inflateEnd(&z);
    return r == Z_STREAM_END;
}
#endif

typedef uint8_t u8x4 __attribute__((vector_size(4)));
typedef int16_t i16x4 __attribute__((vector_size(8)));
static inline i16x4 get(const uint8_t *p, int n)
{
    u8x4 v = { 0 };
    if (n == 4) memcpy(&v, p, 4); else memcpy(&v, p, 3);
    return __builtin_convertvector(v, i16x4);
}
static inline i16x4 put(uint8_t *p, i16x4 x, int n)             /* the low byte of each; returns what was written */
{
    u8x4 v = __builtin_convertvector(x, u8x4);
    if (n == 4) memcpy(p, &v, 4); else memcpy(p, &v, 3);
    return x & 255;
}
static inline i16x4 size(i16x4 x) { i16x4 s = x >> 15; return (x ^ s) - s; }

static inline __attribute__((always_inline)) void sub(uint8_t *x, size_t w, int n)
{
    i16x4 a = { 0 };
    for (size_t i = 0; i < w; i += (size_t)n) a = put(x + i, get(x + i, n) + a, n);
}
static inline __attribute__((always_inline)) void average(uint8_t *x, const uint8_t *up, size_t w, int n)
{
    i16x4 a = { 0 };
    for (size_t i = 0; i < w; i += (size_t)n) a = put(x + i, get(x + i, n) + ((a + get(up + i, n)) >> 1), n);
}
static inline __attribute__((always_inline)) void paeth(uint8_t *x, const uint8_t *up, size_t w, int n)
{
    i16x4 a = { 0 }, c = { 0 };
    for (size_t i = 0; i < w; i += (size_t)n) {
        i16x4 b = get(up + i, n), pa = b - c, pb = a - c, pc = size(pa + pb);
        pa = size(pa); pb = size(pb);
        i16x4 take_a = (pa <= pb) & (pa <= pc), take_b = ~take_a & (pb <= pc), take_c = ~(take_a | take_b);
        a = put(x + i, get(x + i, n) + ((a & take_a) | (b & take_b) | (c & take_c)), n);
        c = b;
    }
}
static void one_by_one(int filter, uint8_t *x, const uint8_t *up, size_t w, size_t n)          /* 1 or 2 bytes a pixel */
{
    for (size_t i = 0; i < w; i++) {
        int a = i >= n ? x[i - n] : 0, b = up ? up[i] : 0, c = up && i >= n ? up[i - n] : 0, p;
        if (filter == 1) p = a;
        else if (filter == 3) p = (a + b) >> 1;
        else {
            int pa = b - c, pb = a - c, pc = pa + pb;
            pa = pa < 0 ? -pa : pa; pb = pb < 0 ? -pb : pb; pc = pc < 0 ? -pc : pc;
            p = pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
        }
        x[i] = (uint8_t)(x[i] + p);
    }
}

/* raw: h rows, a filter byte and w pixels of n bytes each; they are undone in place. out: the same without the filter bytes,
 * and with an alpha of 255 if a pixel has one byte more there. 0: a filter that does not exist, nothing changed yet */
int mew_png_rows(uint8_t *raw, uint8_t *out, uint32_t w, uint32_t h, int n, int out_n)
{
    size_t row = (size_t)w * (size_t)n;
    for (uint32_t y = 0; y < h; y++) if (raw[y * (row + 1)] > 4) return 0;
    const uint8_t *up = NULL;
    for (uint32_t y = 0; y < h; y++) {
        uint8_t *x = raw + y * (row + 1) + 1;
        int f = x[-1];
        if (!up) f = f == 2 ? 0 : f == 4 ? 1 : f;               /* above the first row there are zeros */
        if (f == 2) for (size_t i = 0; i < row; i++) x[i] = (uint8_t)(x[i] + up[i]);
        else if (f && (n < 3 || !up) && !(f == 1 && n >= 3)) one_by_one(f, x, up, row, (size_t)n);
        else if (f == 1) { if (n == 4) sub(x, row, 4); else sub(x, row, 3); }
        else if (f == 3) { if (n == 4) average(x, up, row, 4); else average(x, up, row, 3); }
        else if (f == 4) { if (n == 4) paeth(x, up, row, 4); else paeth(x, up, row, 3); }
        up = x;
        if (out_n == n) { memcpy(out, x, row); out += row; }
        else if (n == 3) for (uint32_t i = 0; i < w; i++, out += 4) { out[0] = x[3 * i]; out[1] = x[3 * i + 1]; out[2] = x[3 * i + 2]; out[3] = 255; }
        else for (uint32_t i = 0; i < w; i++) { for (int k = 0; k < n; k++) *out++ = x[(size_t)i * (size_t)n + (size_t)k]; *out++ = 255; }
    }
    return 1;
}
