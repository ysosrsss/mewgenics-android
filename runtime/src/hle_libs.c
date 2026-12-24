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
#include <zlib.h>

void w64_add_override(uint64_t va, w64_fn fn, const char *name);
void gpak_sum_init(void);

_Static_assert(sizeof(tinfl_decompressor) <= 0x2af8, "host tinfl_decompressor must fit the guest's slot");
_Static_assert(offsetof(tinfl_decompressor, m_check_adler32) == 0x1c, "m_check_adler32 offset");

/* All 1280 bitmaps come in one piece, 280 MB that become 2.2 GB, and the output is written straight to where it belongs (flags:
 * a zlib header, no wrapping buffer). Those go to the system's zlib: Android's is Chromium's, with NEON. Whatever it does not
 * finish (bad data, no room) is done again by miniz, which then says what the game expects. */
static int zlib_all(tinfl_decompressor *r, const uint8_t *in, size_t *in_size, uint8_t *out, size_t *out_size)
{
    z_stream z = { .next_in = (Bytef *)(uintptr_t)in, .avail_in = (uInt)*in_size, .next_out = out, .avail_out = (uInt)*out_size };
    if (*in_size > 0x7fffffff || *out_size > 0x7fffffff || inflateInit(&z) != Z_OK) return 0;
    int st = inflate(&z, Z_FINISH);
    inflateEnd(&z);
    if (st != Z_STREAM_END) return 0;
    *in_size = z.total_in;
    *out_size = z.total_out;
    r->m_state = 34;                                            /* the last state of tinfl_decompress */
    r->m_check_adler32 = r->m_z_adler32 = (mz_uint32)z.adler;
    return 1;
}
/* tinfl_status tinfl_decompress(tinfl_decompressor *r, const mz_uint8 *pIn_buf_next, size_t *pIn_buf_size,
 *     mz_uint8 *pOut_buf_start, mz_uint8 *pOut_buf_next, size_t *pOut_buf_size, const mz_uint32 decomp_flags) */
static void hle_tinfl_decompress(CPU *c)
{
    static int zlib = -1;
    if (zlib < 0) zlib = getenv("W64_NO_ZLIB") == NULL;
    tinfl_decompressor *r = (tinfl_decompressor *)AP(0);
    if (zlib && r->m_state == 0 && (AU(6) & 7) == (TINFL_FLAG_PARSE_ZLIB_HEADER | TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF)
        && AP(3) == AP(4) && zlib_all(r, (const uint8_t *)AP(1), (size_t *)AP(2), (uint8_t *)AP(4), (size_t *)AP(5))) RET(0 /* TINFL_STATUS_DONE */);
    tinfl_status st = tinfl_decompress((tinfl_decompressor *)AP(0), (const mz_uint8 *)AP(1), (size_t *)AP(2),
                                       (mz_uint8 *)AP(3), (mz_uint8 *)AP(4), (size_t *)AP(5), AU(6));
    RET((uint32_t)(int32_t)st);
}

/* 0x140A24760: DXT5-compress a w x h RGBA image (stb_dxt inlined by the game's atlas code).
 * rcx = dest, rdx = src (w*4 bytes per row), r8d = w, r9d = h; blocks row-major, 16 bytes each,
 * a block row in dest is w*4 bytes. The game calls the colour block with mode left in r8 from the
 * previous call; the normal mode is used here. */
void mew_dxt5_image(uint8_t *dst, const uint8_t *src, int w, int h);         /* dxt5.c */
uint64_t w64_images, w64_images_ns;     /* for the log, gl_bridge.c */
static void hle_dxt5_image(CPU *c)
{
    uint64_t t = w64_now_ns();
    mew_dxt5_image(AP(0), AP(1), AI(2), AI(3));
    __atomic_fetch_add(&w64_images, 1, __ATOMIC_RELAXED);
    __atomic_fetch_add(&w64_images_ns, w64_now_ns() - t, __ATOMIC_RELAXED);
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
