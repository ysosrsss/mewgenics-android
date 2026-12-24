/*
 * dxt5.c - the DXT5 image compressor of the game (hle_libs.c), sixteen pixels at a time.
 *
 * The game compresses every bitmap of its clips when it loads: 320 million pixels, 13 s of work on a PC. This is stb_dxt.h
 * (Sean Barrett, Fabian Giesen; public domain) in its normal mode, written with the vector types of clang, which become NEON or
 * SSE2. It gives the same bytes: the same integers, and the same float operations in the same order. Blocks of one colour, two
 * of five in the game, are remembered. tools/dxt5_test.c compares it with stb_dxt.h.
 */
#pragma clang diagnostic ignored "-Wpsabi"         /* these vectors only go to inline functions */
#define STB_DXT_STATIC
#define STB_DXT_IMPLEMENTATION
#include "../../third_party/stb/stb_dxt.h"
#include <stdint.h>
#include <string.h>

typedef uint8_t  u8x16  __attribute__((vector_size(16)));
typedef int16_t  s16x16 __attribute__((vector_size(32)));
typedef int32_t  s32x16 __attribute__((vector_size(64)));
#define TO(type, v) __builtin_convertvector((v), type)
typedef int32_t  s32x4  __attribute__((vector_size(16)));
typedef int16_t  s16x8  __attribute__((vector_size(16)));
static inline int sum32(s32x16 v)
{
    s32x4 a[4];
    memcpy(a, &v, 64);
    a[0] += a[1] + a[2] + a[3];
    return a[0][0] + a[0][1] + a[0][2] + a[0][3];
}
static inline int sum16(s16x16 v)           /* where the sum fits 16 bits */
{
    s16x8 a[2];
    memcpy(a, &v, 32);
    a[0] += a[1];
    a[0] += __builtin_shufflevector(a[0], a[0], 4, 5, 6, 7, 0, 1, 2, 3);
    return (int16_t)(a[0][0] + a[0][1] + a[0][2] + a[0][3]);
}

static const s32x16 k_index = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };

/* the colour of each pixel out of the four, as stb__MatchColorsBlock: 2 bits each */
static inline uint32_t match(s32x16 r, s32x16 g, s32x16 b, const uint8_t *c, u8x16 *steps)
{
    int dr = c[0] - c[4], dg = c[1] - c[5], db = c[2] - c[6], stop[4];
    for (int i = 0; i < 4; i++) stop[i] = c[4 * i] * dr + c[4 * i + 1] * dg + c[4 * i + 2] * db;
    s32x16 dot = (r * dr + g * dg + b * db) * 2;
    s32x16 low = dot < stop[3] + stop[2];
    s32x16 v = (low & (3 + ((dot < stop[1] + stop[3]) * 2))) | (~low & (dot < stop[2] + stop[0]) & 2);     /* true is -1 */
    u8x16 s = TO(u8x16, v);
    uint64_t q[2];
    *steps = s;
    memcpy(q, &s, 16);
    for (int i = 0; i < 2; i++) {
        q[i] = (q[i] | q[i] >> 6) & 0x000F000F000F000Full;
        q[i] = (q[i] | q[i] >> 12) & 0x000000FF000000FFull;
        q[i] = (q[i] | q[i] >> 24) & 0xFFFF;
    }
    return (uint32_t)(q[0] | q[1] << 16);
}

static void alpha_block(uint8_t *dst, u8x16 a8)
{
    int mx = __builtin_reduce_max(a8), mn = __builtin_reduce_min(a8), dist = mx - mn;
    int bias = (dist < 8 ? dist - 1 : dist / 2 + 2) - mn * 7;
    s16x16 a = TO(s16x16, a8) * 7 + (int16_t)bias, t, ind;
    t = a >= (int16_t)(dist * 4); ind = t & 4; a -= t & (int16_t)(dist * 4);
    t = a >= (int16_t)(dist * 2); ind += t & 2; a -= t & (int16_t)(dist * 2);
    ind -= a >= (int16_t)dist;
    ind = -ind & 7;
    ind ^= (ind < 2) & 1;
    u8x16 v = TO(u8x16, ind);
    uint64_t q[2];
    memcpy(q, &v, 16);
    for (int i = 0; i < 2; i++) {
        q[i] = (q[i] | q[i] >> 5) & 0x003F003F003F003Full;
        q[i] = (q[i] | q[i] >> 10) & 0x00000FFF00000FFFull;
        q[i] = (q[i] | q[i] >> 20) & 0xFFFFFF;
    }
    uint64_t out = (uint64_t)mx | (uint64_t)mn << 8 | q[0] << 16 | q[1] << 40;
    memcpy(dst, &out, 8);
}

static void colour_block(uint8_t *dst, u8x16 r8, u8x16 g8, u8x16 b8)
{
    int hr = __builtin_reduce_max(r8), hg = __builtin_reduce_max(g8), hb = __builtin_reduce_max(b8);
    int lr = __builtin_reduce_min(r8), lg = __builtin_reduce_min(g8), lb = __builtin_reduce_min(b8);
    uint32_t mask;
    unsigned short c0, c1;
    if (hr == lr && hg == lg && hb == lb) {
        mask = 0xaaaaaaaa;
        c0 = (unsigned short)((stb__OMatch5[hr][0] << 11) | (stb__OMatch6[hg][0] << 5) | stb__OMatch5[hb][0]);
        c1 = (unsigned short)((stb__OMatch5[hr][1] << 11) | (stb__OMatch6[hg][1] << 5) | stb__OMatch5[hb][1]);
    } else {
        s16x16 rs = TO(s16x16, r8), gs = TO(s16x16, g8), bs = TO(s16x16, b8);
        s32x16 r = TO(s32x16, r8), g = TO(s32x16, g8), b = TO(s32x16, b8);
        int sr = sum32(r), sg = sum32(g), sb = sum32(b);
        /* stb__OptimizeColorsBlock: the axis along which the colours lie, and the two pixels at its ends */
        s16x16 er = rs - (int16_t)((sr + 8) >> 4), eg = gs - (int16_t)((sg + 8) >> 4), eb = bs - (int16_t)((sb + 8) >> 4);
        s32x16 xr = TO(s32x16, er), xg = TO(s32x16, eg), xb = TO(s32x16, eb);
        float c[6] = { sum32(xr * xr) / 255.0f, sum32(xr * xg) / 255.0f, sum32(xr * xb) / 255.0f,
                       sum32(xg * xg) / 255.0f, sum32(xg * xb) / 255.0f, sum32(xb * xb) / 255.0f };
        float vr = (float)(hr - lr), vg = (float)(hg - lg), vb = (float)(hb - lb);
        for (int i = 0; i < 4; i++) {
            float a = vr * c[0] + vg * c[1] + vb * c[2], d = vr * c[1] + vg * c[3] + vb * c[4], e = vr * c[2] + vg * c[4] + vb * c[5];
            vr = a; vg = d; vb = e;
        }
        double magn = fabs(vr);
        if (fabs(vg) > magn) magn = fabs(vg);
        if (fabs(vb) > magn) magn = fabs(vb);
        int ir = 299, ig = 587, ib = 114;
        if (!(magn < 4.0f)) { magn = 512.0 / magn; ir = (int)(vr * magn); ig = (int)(vg * magn); ib = (int)(vb * magn); }
        s32x16 dot = (r * ir + g * ig + b * ib) * 16;
        int lo = __builtin_reduce_min(dot + k_index) & 15, hi = 15 - (__builtin_reduce_max(dot + (15 - k_index)) & 15);    /* the first of equals */
        c0 = stb__As16Bit(r8[hi], g8[hi], b8[hi]);
        c1 = stb__As16Bit(r8[lo], g8[lo], b8[lo]);
        uint8_t pal[16];
        u8x16 steps = { 0 };
        mask = 0;
        if (c0 != c1) { stb__EvalColors(pal, c0, c1); mask = match(r, g, b, pal, &steps); }
        /* stb__RefineBlock, once: the ends that fit these steps best */
        unsigned short o0 = c0, o1 = c1;
        if ((mask ^ (mask << 2)) < 4) {
            int mr = (sr + 8) >> 4, mg = (sg + 8) >> 4, mb = (sb + 8) >> 4;
            c0 = (unsigned short)((stb__OMatch5[mr][0] << 11) | (stb__OMatch6[mg][0] << 5) | stb__OMatch5[mb][0]);
            c1 = (unsigned short)((stb__OMatch5[mr][1] << 11) | (stb__OMatch6[mg][1] << 5) | stb__OMatch5[mb][1]);
        } else {
            /* weight of the first end in thirds: steps 0, 1, 2, 3 are 3, 0, 2, 1 */
            u8x16 w8 = ((u8x16)(steps == 0) & 3) | ((u8x16)(steps == 2) & 2) | ((u8x16)(steps == 3) & 1);
            s16x16 w = TO(s16x16, w8), u = 3 - w;
            int xx = sum16(w * w), yy = sum16(u * u), xy = sum16(w * u);
            int ar = sum16(w * rs), ag = sum16(w * gs), ab = sum16(w * bs);
            int zr = 3 * sr - ar, zg = 3 * sg - ag, zb = 3 * sb - ab;
            float f = 3.0f / 255.0f / (xx * yy - xy * xy);
            c0 = (unsigned short)(stb__Quantize5((ar * yy - zr * xy) * f) << 11);
            c0 |= (unsigned short)(stb__Quantize6((ag * yy - zg * xy) * f) << 5);
            c0 |= stb__Quantize5((ab * yy - zb * xy) * f);
            c1 = (unsigned short)(stb__Quantize5((zr * xx - ar * xy) * f) << 11);
            c1 |= (unsigned short)(stb__Quantize6((zg * xx - ag * xy) * f) << 5);
            c1 |= stb__Quantize5((zb * xx - ab * xy) * f);
        }
        if (c0 != o0 || c1 != o1) {
            mask = 0;
            if (c0 != c1) { stb__EvalColors(pal, c0, c1); mask = match(r, g, b, pal, &steps); }
        }
    }
    if (c0 < c1) { unsigned short t = c1; c1 = c0; c0 = t; mask ^= 0x55555555; }
    uint64_t out = c0 | (uint32_t)c1 << 16 | (uint64_t)mask << 32;
    memcpy(dst, &out, 8);
}

/* src: w x h pixels of 4 bytes, without gaps; dst: rows of blocks, one every w * 4 bytes */
void mew_dxt5_image(uint8_t *dst, const uint8_t *src, int w, int h)
{
    if (w <= 0 || h <= 0) return;
    int bw = (w - 1) / 4 + 1, bh = (h - 1) / 4 + 1;
    size_t stride = (size_t)w * 4;
    uint32_t one = 0;
    uint8_t one_block[16];
    int have = 0;
    for (int by = 0; by < bh; by++) {
        const uint8_t *s = src + (size_t)by * 4 * stride;
        uint8_t *d = dst + (size_t)by * stride;
        for (int bx = 0; bx < bw; bx++, s += 16, d += 16) {
            u8x16 p0, p1, p2, p3;
            memcpy(&p0, s, 16); memcpy(&p1, s + stride, 16); memcpy(&p2, s + 2 * stride, 16); memcpy(&p3, s + 3 * stride, 16);
            uint32_t first;
            uint64_t t[2];
            memcpy(&first, s, 4);
            uint32_t v4[4] = { first, first, first, first };
            u8x16 f;
            memcpy(&f, v4, 16);
            u8x16 differs = (p0 ^ f) | (p1 ^ f) | (p2 ^ f) | (p3 ^ f);
            memcpy(t, &differs, 16);
            int uniform = !(t[0] | t[1]);
            if (uniform && have && one == first) { memcpy(d, one_block, 16); continue; }
            u8x16 a = __builtin_shufflevector(p0, p1, 0, 4, 8, 12, 16, 20, 24, 28, 1, 5, 9, 13, 17, 21, 25, 29);     /* r r r r r r r r g g ... */
            u8x16 b = __builtin_shufflevector(p2, p3, 0, 4, 8, 12, 16, 20, 24, 28, 1, 5, 9, 13, 17, 21, 25, 29);
            u8x16 c = __builtin_shufflevector(p0, p1, 2, 6, 10, 14, 18, 22, 26, 30, 3, 7, 11, 15, 19, 23, 27, 31);
            u8x16 e = __builtin_shufflevector(p2, p3, 2, 6, 10, 14, 18, 22, 26, 30, 3, 7, 11, 15, 19, 23, 27, 31);
            alpha_block(d, __builtin_shufflevector(c, e, 8, 9, 10, 11, 12, 13, 14, 15, 24, 25, 26, 27, 28, 29, 30, 31));
            colour_block(d + 8, __builtin_shufflevector(a, b, 0, 1, 2, 3, 4, 5, 6, 7, 16, 17, 18, 19, 20, 21, 22, 23),
                         __builtin_shufflevector(a, b, 8, 9, 10, 11, 12, 13, 14, 15, 24, 25, 26, 27, 28, 29, 30, 31),
                         __builtin_shufflevector(c, e, 0, 1, 2, 3, 4, 5, 6, 7, 16, 17, 18, 19, 20, 21, 22, 23));
            if (uniform) { have = 1; one = first; memcpy(one_block, d, 16); }
        }
    }
}
