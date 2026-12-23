/*
 * hle_libs.c - host implementations of hot library code the game links statically.
 *
 * tinfl_decompress (miniz, 0x140B8FF30): inflates every zlib-compressed SWF bitmap at start-up
 * (1815 of them); lifted it is the single hottest function. The guest's mz_inflate keeps the
 * tinfl_decompressor inside its own state block and touches only m_state (tinfl_init) and
 * m_check_adler32, which sit at the same offsets in every miniz version, so the host decoder
 * can own the rest of the structure.
 */
#define MINIZ_NO_STDIO
#define MINIZ_NO_ARCHIVE_APIS
#define MINIZ_NO_TIME
#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#include "../../third_party/miniz/miniz.c"
#include "w64.h"
#include "mew_build.h"
#include <stddef.h>
#define STB_DXT_IMPLEMENTATION
#include "../../third_party/stb/stb_dxt.h"

void w64_add_override(uint64_t va, w64_fn fn, const char *name);
void gpak_sum_init(void);

_Static_assert(sizeof(tinfl_decompressor) <= 0x2af8, "host tinfl_decompressor must fit the guest's slot");
_Static_assert(offsetof(tinfl_decompressor, m_check_adler32) == 0x1c, "m_check_adler32 offset");

/* tinfl_status tinfl_decompress(tinfl_decompressor *r, const mz_uint8 *pIn_buf_next, size_t *pIn_buf_size,
 *     mz_uint8 *pOut_buf_start, mz_uint8 *pOut_buf_next, size_t *pOut_buf_size, const mz_uint32 decomp_flags) */
static void hle_tinfl_decompress(CPU *c)
{
    tinfl_status st = tinfl_decompress((tinfl_decompressor *)AP(0), (const mz_uint8 *)AP(1), (size_t *)AP(2),
                                       (mz_uint8 *)AP(3), (mz_uint8 *)AP(4), (size_t *)AP(5), AU(6));
    RET((uint32_t)(int32_t)st);
}

/* 0x140A24760: DXT5-compress a w x h RGBA image (stb_dxt inlined by the game's atlas code).
 * rcx = dest, rdx = src (w*4 bytes per row), r8d = w, r9d = h; blocks row-major, 16 bytes each,
 * a block row in dest is w*4 bytes. The game calls the colour block with mode left in r8 from the
 * previous call; the normal mode is used here. */
static void hle_dxt5_image(CPU *c)
{
    uint8_t *dst = AP(0);
    const uint8_t *src = AP(1);
    int w = AI(2), h = AI(3);
    if (h > 0) {
        int bh = (h - 1) / 4 + 1, bw = w > 0 ? (w - 1) / 4 + 1 : 0;
        size_t stride = (size_t)w * 4;
        for (int by = 0; by < bh; by++)
            for (int bx = 0; bx < bw; bx++) {
                uint8_t blk[64];
                const uint8_t *s = src + (size_t)by * 4 * stride + (size_t)bx * 16;
                for (int r = 0; r < 4; r++) memcpy(blk + 16 * r, s + (size_t)r * stride, 16);
                stb_compress_dxt_block(dst + (size_t)by * stride + (size_t)bx * 16, blk, 1, STB_DXT_NORMAL);
            }
    }
    RETV();
}

/* 0x140331E70: std::streamsize std::filebuf::xsgetn(char *dst, std::streamsize n), how the game reads every file of
 * resources.gpak. Microsoft's asks fread for 4095 bytes at a time, one less than the buffer of a FILE, so each piece is a system
 * call of its own and is copied twice: 250 000 times while the game loads 1 GB. This is the same function, asking for all of it
 * at once: fread then reads whole blocks straight to where they belong. */
static uint64_t g_fread;
static void hle_filebuf_read(CPU *c)
{
    uint64_t fb = A(0), dst = A(1), next = rd64(fb + 0x38), avail = rd64(fb + 0x50);    /* IGnext, IGcount */
    int64_t n = (int64_t)A(2), left = n;
    if (n <= 0) RET(0);
    if (rd64(fb + 0x68)) {                                      /* a codecvt: std::streambuf::xsgetn */
        while (left > 0) {
            int64_t k = rd64(next) ? (int32_t)rd32(avail) : 0;
            if (k > 0) {
                if (k > left) k = left;
                memcpy((void *)(uintptr_t)dst, (const void *)(uintptr_t)rd64(next), (size_t)k);
                wr32(avail, rd32(avail) - (uint32_t)k);
                wr64(next, rd64(next) + (uint64_t)k);
            } else {
                uint32_t ch = (uint32_t)w64_callv(c, rd64(rd64(fb) + 0x38), 1, &fb, 0);         /* uflow() */
                if (ch == 0xffffffffu) break;
                wr8(dst, (uint8_t)ch);
                k = 1;
            }
            dst += (uint64_t)k; left -= k;
        }
        RET((uint64_t)(n - left));
    }
    int64_t k = rd64(next) ? (int32_t)rd32(avail) : 0;          /* what is in the buffer, such as a character put back */
    if (k) {
        if ((uint64_t)k > (uint64_t)left) k = left;
        memcpy((void *)(uintptr_t)dst, (const void *)(uintptr_t)rd64(next), (size_t)k);
        wr32(avail, rd32(avail) - (uint32_t)k);
        wr64(next, rd64(next) + (uint64_t)k);
        dst += (uint64_t)k; left -= k;
    }
    uint64_t file = rd64(fb + 0x80), first = rd64(fb + 0x18);   /* Myfile, IGfirst */
    if (file) {
        if (rd64(first) == fb + 0x70) {                         /* reading from the put-back character: back to the FILE's buffer */
            uint64_t b = rd64(fb + 0x88), e = rd64(fb + 0x90);
            wr64(first, b); wr64(next, b); wr32(avail, (uint32_t)(e - b));
        }
        if (left > 0) {
            uint64_t a[4] = { dst, 1, (uint64_t)left, file };
            left -= (int64_t)w64_callv(c, g_fread, 4, a, 0);
        }
    }
    RET((uint64_t)(n - left));
}
static void filebuf_read_init(void)
{
    uint64_t call = mew_build->filebuf_read + 0x165;            /* its first call of fread */
    int32_t rel;
    if (!mew_build->filebuf_read || rd8(call) != 0xe8 || getenv("W64_NO_BIG_READS")) return;
    memcpy(&rel, (const void *)(uintptr_t)(call + 1), 4);
    g_fread = call + 5 + (uint64_t)(int64_t)rel;
    w64_add_override(mew_build->filebuf_read, hle_filebuf_read, "std::filebuf::xsgetn");
}

void hle_libs_init(void)
{
    if (mew_build->dxt5) w64_add_override(mew_build->dxt5, hle_dxt5_image, "DXT5 image compressor (stb_dxt)");
    if (mew_build->tinfl) w64_add_override(mew_build->tinfl, hle_tinfl_decompress, "tinfl_decompress (miniz)");
    gpak_sum_init();
    filebuf_read_init();
}
