/* mew_dxt5_decode (runtime/src/dxt5.c) against bcdec.h: the same bytes for random, compressed and empty blocks, and the speed.
 *   clang -O2 -o /tmp/dec tools/dxt5_decode_test.c runtime/src/dxt5.c -lm && /tmp/dec [rounds of 65536 blocks] */
#define BCDEC_IMPLEMENTATION
#include "../third_party/stb/bcdec.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

int mew_dxt5_decode(uint8_t *dst, const uint8_t *src, int w, int h);
void mew_dxt5_image(uint8_t *dst, const uint8_t *src, int w, int h);
static uint64_t rng = 88172645463325252ull;
static uint64_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return rng; }
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec + (double)t.tv_nsec * 1e-9; }
int main(int argc, char **argv)
{
    enum { W = 1024, H = 1024, N = W * H };
    static uint8_t in[N], a[N * 4 + 16], b[N * 4 + 16], pic[N * 4];
    int rounds = argc > 1 ? atoi(argv[1]) : 100;
    double ta = 0, tb = 0;
    for (int r = 0; r < rounds; r++) {
        if (r % 3 == 2) {                                   /* what the game makes: smooth colours, a lot of nothing */
            for (int i = 0; i < N; i++) {
                int x = i % W, y = i / W;
                uint32_t c = ((x / 64 + y / 64 + r) % 3) ? (uint32_t)(x * (r + 1) / 9 + y * 65536 / 7) & 0xFFFFFF : 0;
                c |= c ? (uint32_t)(x + y + (int)(rnd() % 9)) << 24 : 0;
                memcpy(pic + 4 * (size_t)i, &c, 4);
            }
            mew_dxt5_image(in, pic, W, H);
        } else for (size_t i = 0; i < N; i += 16) {
            uint64_t q[2] = { rnd(), rnd() };
            uint64_t k = rnd() % 16;
            if (k == 0) q[0] = q[1] = 0;
            if (k == 1) q[0] = 0;
            if (k == 2) q[1] = 0;
            if (k == 3) q[0] = (q[0] & ~0xFFFFull) | (q[0] & 0xFF) * 0x101;
            if (r % 3 == 1 && k > 3) { uint64_t s = (uint64_t)r * 21845 + i / 16; q[0] = (q[0] & ~0xFFFFull) | (s & 0xFFFF); q[1] = (q[1] & ~0xFFFFFFFFull) | (s * 40503 & 0xFFFFFFFF); }      /* all alpha pairs */
            memcpy(in + i, q, 16);
        }
        memset(a + N * 4, 77, 16); memset(b + N * 4, 77, 16);
        double t0 = now();
        for (int y = 0; y < H; y += 4) for (int x = 0; x < W; x += 4) bcdec_bc3(in + (size_t)y / 4 * W * 4 + (size_t)x * 4, a + ((size_t)y * W + (size_t)x) * 4, W * 4);
        double t1 = now();
        if (!mew_dxt5_decode(b, in, W, H)) { puts("no vector version here"); return 0; }
        double t2 = now();
        ta += t1 - t0; tb += t2 - t1;
        if (memcmp(a, b, sizeof a)) {
            for (size_t i = 0; i < sizeof a; i++) if (a[i] != b[i]) { printf("round %d byte %zu: %d, not %d\n", r, i, b[i], a[i]); break; }
            return 1;
        }
    }
    printf("%d x 65536 blocks the same; bcdec.h %.2f ms, vectors %.2f ms for 1 Mpx\n", rounds, ta * 1000 / rounds, tb * 1000 / rounds);
    return 0;
}
