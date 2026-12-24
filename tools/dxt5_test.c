/* runtime/src/dxt5.c against stb_dxt.h: the same bytes for random and picture-like blocks, and how much faster it is.
 *   clang -O2 -fwrapv -ffp-contract=off -o /tmp/dxt5 tools/dxt5_test.c runtime/src/dxt5.c -lm && /tmp/dxt5 [millions of blocks] */
#define STB_DXT_STATIC
#define STB_DXT_IMPLEMENTATION
#include "../third_party/stb/stb_dxt.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

void mew_dxt5_image(uint8_t *dst, const uint8_t *src, int w, int h);
static uint64_t rng = 88172645463325252ull;
static uint32_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return (uint32_t)(rng >> 11); }
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec + (double)t.tv_nsec * 1e-9; }
static void stb_image(uint8_t *dst, const uint8_t *src, int w, int h)
{
    for (int y = 0; y < h; y += 4)
        for (int x = 0; x < w; x += 4) {
            uint8_t b[64];
            for (int r = 0; r < 4; r++) memcpy(b + 16 * r, src + ((size_t)(y + r) * (size_t)w + (size_t)x) * 4, 16);
            stb_compress_dxt_block(dst + (size_t)y / 4 * (size_t)w * 4 + (size_t)x * 4, b, 1, STB_DXT_NORMAL);
        }
}
static void block(uint8_t *p, size_t stride, int kind)
{
    uint8_t a[4], b[4];
    for (int i = 0; i < 4; i++) { a[i] = (uint8_t)rnd(); b[i] = kind & 1 ? (uint8_t)(a[i] + rnd() % 9) : (uint8_t)rnd(); }
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++) {
            uint8_t *q = p + (size_t)y * stride + (size_t)x * 4;
            uint32_t t = rnd() % 256;
            for (int i = 0; i < 4; i++)
                q[i] = kind < 2 ? (uint8_t)rnd() : kind < 4 ? (uint8_t)((a[i] * t + b[i] * (255 - t)) / 255) : kind < 6 ? (t & 1 ? a[i] : b[i]) : kind < 7 ? a[i]
                     : kind < 9 ? (uint8_t)(i == 3 ? t : a[i]) : kind < 10 ? (uint8_t)(i == 3 ? 255 : rnd() % 3 * 127) : (uint8_t)(i == 3 || t < 100 ? 0 : a[i]);
        }
}
int main(int argc, char **argv)
{
    enum { W = 1024, H = 1024 };
    int rounds = argc > 1 ? atoi(argv[1]) * 16 : 160;
    uint8_t *src = malloc(W * H * 4), *x = malloc(W * H * 4), *y = malloc(W * H * 4);
    long bad = 0;
    double ts = 0, tm = 0;
    memset(x, 0, W * H * 4); memset(y, 0, W * H * 4);
    for (int r = 0; r < rounds; r++) {
        for (int by = 0; by < H; by += 4) for (int bx = 0; bx < W; bx += 4) block(src + (by * W + bx) * 4, W * 4, (int)(rnd() % 11));
        double t0 = now(); stb_image(x, src, W, H);
        double t1 = now(); mew_dxt5_image(y, src, W, H);
        double t2 = now();
        ts += t1 - t0; tm += t2 - t1;
        for (int i = 0; i < W * H * 1; i += 16) if (memcmp(x + i, y + i, 16)) {
            if (bad++ < 5) { fprintf(stderr, "block %d differs:", i / 16); for (int k = 0; k < 16; k++) fprintf(stderr, " %02x/%02x", x[i + k], y[i + k]); fputc('\n', stderr); }
        }
    }
    printf("%ld blocks, %ld different; stb_dxt %.0f ns a block, ours %.0f ns\n", (long)rounds * W * H / 16, bad,
           ts * 1e9 * 16 / ((double)rounds * W * H), tm * 1e9 * 16 / ((double)rounds * W * H));
    return bad != 0;
}
