/*
 * gl_es.c - desktop GL 3.2 core on an OpenGL ES 3.1+ context.
 *
 * Every function here is registered for both modes and falls through to the
 * plain thunk on a desktop context. On ES:
 *  - shaders: GLSL 150 -> ESSL 3.10 (glsl_xlate.cpp), type from glCreateShader
 *  - calls ES lacks: glPolygonMode/glPointSize/glBindFragDataLocation (no-op),
 *    glClearDepth/glDepthRange (float variants), glDrawBuffer -> glDrawBuffers,
 *    glMapBuffer -> glMapBufferRange, caps ES rejects in glEnable/glDisable
 *  - texture formats: unsized/BGRA/desktop-only combinations -> ES ones
 */
#include "sdl_bridge.h"
#include <errno.h>
#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>
#define BCDEC_IMPLEMENTATION
#include "../../third_party/stb/bcdec.h"

void *gl_host_proc(const char *name);
char *w64_glsl_to_essl(const char *src, int gl_type, int es_version);
typedef struct { const char *name; w64_fn fn; } gl_thunk_t;
extern const gl_thunk_t gl_thunks[];
extern const unsigned gl_thunk_count;

static w64_fn thunk(const char *name)
{
    int lo = 0, hi = (int)gl_thunk_count - 1;
    while (lo <= hi) {
        int m = (lo + hi) / 2, r = strcmp(name, gl_thunks[m].name);
        if (!r) return gl_thunks[m].fn;
        if (r < 0) hi = m - 1; else lo = m + 1;
    }
    return NULL;
}
#define DESKTOP(name) do { static w64_fn f_; if (!f_) f_ = thunk(name); f_(c); return; } while (0)
#define HOST(var, name, type) static __typeof__(type) var; if (!var) var = (__typeof__(type))gl_host_proc(name)

/* ---------------------------------------------------------------- shaders */
#define MAX_SH 65536
static uint16_t g_sh_type[MAX_SH];
static void es_glCreateShader(CPU *c)
{
    HOST(p, "glCreateShader", uint32_t (*)(uint32_t));
    uint32_t t = AU(0), id = p(t);
    if (id < MAX_SH) g_sh_type[id] = (uint16_t)t;
    RET(id);
}

/* The translations are kept in <user>/shaders-<version>: glslang and SPIRV-Cross need 5-20 ms for each of the game's shaders,
 * at every start and on the game thread. The driver keeps what it compiles from them by itself. Raise the version when
 * glsl_xlate.cpp gives something else than before. W64_NO_SHADER_CACHE=1 turns it off. (The idea of keeping shaders is from
 * MaximilianoCortes/mewdroid-DS.) */
#define XLATE_VERSION 1
static uint64_t fnv64(uint64_t h, const char *p, size_t n) { while (n--) h = (h ^ (uint8_t)*p++) * 0x100000001b3ull; return h; }
static int shader_file(char *fn, size_t max, const char *src, int type)
{
    static int on = -1;
    if (on < 0) {
        on = !getenv("W64_NO_SHADER_CACHE") && w64_userdir[0];
        snprintf(fn, max, "%s/shaders-%d", w64_userdir, XLATE_VERSION);
        if (on && mkdir(fn, 0775) && errno != EEXIST) on = 0;
    }
    size_t n = strlen(src);
    uint64_t a = fnv64(0xcbf29ce484222325ull ^ (uint64_t)type, src, n), b = fnv64(a * 31 + n, src, n);
    snprintf(fn, max, "%s/shaders-%d/%016llx%016llx", w64_userdir, XLATE_VERSION, (unsigned long long)a, (unsigned long long)b);
    return on;
}
static char *shader_load(const char *fn)
{
    FILE *f = fopen(fn, "rb");
    if (!f) return NULL;
    char *r = NULL;
    long n = fseek(f, 0, SEEK_END) ? -1 : ftell(f);
    if (n > 1 && n < (1 << 24) && (r = malloc((size_t)n + 1))) {
        rewind(f);
        size_t got = fread(r, 1, (size_t)n, f);
        r[got] = 0;
        if (got != (size_t)n || r[n - 1] != '\n' || strncmp(r, "#version", 8)) { free(r); r = NULL; }     /* cut short */
    }
    fclose(f);
    return r;
}
static void shader_save(const char *fn, const char *text)
{
    char tmp[1200];
    snprintf(tmp, sizeof tmp, "%s.tmp", fn);
    FILE *f = fopen(tmp, "wb");
    if (!f) return;
    size_t n = strlen(text);
    int ok = fwrite(text, 1, n, f) == n;
    ok = !fclose(f) && ok;
    if (!ok || rename(tmp, fn)) unlink(tmp);
}

char *w64_gl_translate_shader(const char *src, uint32_t shader)
{
    int type = shader < MAX_SH ? g_sh_type[shader] : 0;
    if (!type) type = 0x8B31;
    char fn[1100];
    int keep = shader_file(fn, sizeof fn, src, type);
    char *r = keep ? shader_load(fn) : NULL;
    if (!r) {
        r = w64_glsl_to_essl(src, type, 310);
        if (r && keep) shader_save(fn, r);
    }
    if (!r) {
        w64_log("[gl-es] shader %u (type %#x) not translated; source follows\n%s", shader, type, src);
        return NULL;
    }
    if (getenv("W64_SHADER_DUMP")) {
        static int n;
        char fn[1024];
        snprintf(fn, sizeof fn, "%s/es_%03d_%u.glsl", getenv("W64_SHADER_DUMP"), n++, shader);
        FILE *f = fopen(fn, "w"); if (f) { fputs(r, f); fclose(f); }
    }
    return r;
}

/* ---------------------------------------------------------------- no-ops and float variants */
static void es_glPolygonMode(CPU *c) { if (!w64_gles) DESKTOP("glPolygonMode"); RETV(); }
static void es_glPointSize(CPU *c) { if (!w64_gles) DESKTOP("glPointSize"); RETV(); }
static void es_glBindFragDataLocation(CPU *c) { if (!w64_gles) DESKTOP("glBindFragDataLocation"); RETV(); }
static void es_glClearDepth(CPU *c)
{
    if (!w64_gles) DESKTOP("glClearDepth");
    HOST(p, "glClearDepthf", void (*)(float));
    p((float)AD(0));
    RETV();
}
static void es_glDepthRange(CPU *c)
{
    if (!w64_gles) DESKTOP("glDepthRange");
    HOST(p, "glDepthRangef", void (*)(float, float));
    p((float)AD(0), (float)AD(1));
    RETV();
}
static void es_glDrawBuffer(CPU *c)
{
    if (!w64_gles) DESKTOP("glDrawBuffer");
    HOST(p, "glDrawBuffers", void (*)(int32_t, const uint32_t *));
    uint32_t m = AU(0);
    if (m == 0x0404 /* GL_FRONT */ || m == 0x0408 /* FRONT_AND_BACK */) m = 0x0405;   /* GL_BACK */
    p(1, &m);
    RETV();
}
static void es_glMapBuffer(CPU *c)
{
    if (!w64_gles) DESKTOP("glMapBuffer");
    HOST(sz, "glGetBufferParameteri64v", void (*)(uint32_t, uint32_t, int64_t *));
    HOST(mr, "glMapBufferRange", void *(*)(uint32_t, intptr_t, intptr_t, uint32_t));
    uint32_t t = AU(0), acc = AU(1);
    int64_t n = 0;
    sz(t, 0x8764 /* GL_BUFFER_SIZE */, &n);
    uint32_t bits = acc == 0x88B8 ? 0x1 : acc == 0x88B9 ? 0x2 : 0x3;   /* READ_ONLY / WRITE_ONLY / READ_WRITE */
    RET((uintptr_t)mr(t, 0, (intptr_t)n, bits));
}
static int es_cap_ok(uint32_t cap)
{
    switch (cap) {
    case 0x8642: /* PROGRAM_POINT_SIZE */ case 0x8DB9: /* FRAMEBUFFER_SRGB */ case 0x0B20: /* LINE_SMOOTH */
    case 0x0B41: /* POLYGON_SMOOTH */ case 0x809D: /* MULTISAMPLE */ case 0x884F: /* TEXTURE_CUBE_MAP_SEAMLESS */
    case 0x864F: /* DEPTH_CLAMP */ case 0x8861: /* POINT_SPRITE */ case 0x0B10: /* POINT_SMOOTH */
    case 0x2A02: /* POLYGON_OFFSET_LINE */ case 0x2A01: /* POLYGON_OFFSET_POINT */ case 0x0BF2: /* COLOR_LOGIC_OP */
        return 0;
    }
    return 1;
}
static uint32_t es_cap(uint32_t cap) { return cap == 0x8F9D /* PRIMITIVE_RESTART */ ? 0x8D69 : cap; }
static void es_glEnable(CPU *c)
{
    if (!w64_gles) DESKTOP("glEnable");
    HOST(p, "glEnable", void (*)(uint32_t));
    if (es_cap_ok(AU(0))) p(es_cap(AU(0)));
    RETV();
}
static void es_glDisable(CPU *c)
{
    if (!w64_gles) DESKTOP("glDisable");
    HOST(p, "glDisable", void (*)(uint32_t));
    if (es_cap_ok(AU(0))) p(es_cap(AU(0)));
    RETV();
}

/* ---------------------------------------------------------------- S3TC fallback */
/* The game compresses its texture atlases to DXT5 itself and creates them the desktop way:
 * glTexImage3D with a compressed internal format and no data, then glCompressedTexSubImage3D.
 * OpenGL ES does not allow compressed formats in glTexImage*, so even on drivers that expose
 * S3TC (Adreno 840 in the Galaxy Z Fold8) the atlas gets no storage and the battle floor and
 * scenery are missing. On ES the textures are therefore always stored as RGBA8 and the blocks
 * decoded on upload (verified on Adreno 730 and 840). W64_S3TC=1 tries the driver's S3TC. */
static int g_s3tc = -1;
static int has_s3tc(void)
{
    if (g_s3tc >= 0) return g_s3tc;
    HOST(gi, "glGetIntegerv", void (*)(uint32_t, int32_t *));
    HOST(gs, "glGetStringi", const char *(*)(uint32_t, uint32_t));
    int32_t n = 0;
    gi(0x821D /* GL_NUM_EXTENSIONS */, &n);
    g_s3tc = 0;
    for (int32_t i = 0; i < n; i++) {
        const char *e = gs(0x1F03, (uint32_t)i);
        if (e && (!strcmp(e, "GL_EXT_texture_compression_s3tc") || !strcmp(e, "GL_NV_texture_compression_s3tc"))) g_s3tc = 1;
    }
    int drv = g_s3tc;
    if (!getenv("W64_S3TC") || getenv("W64_NO_S3TC")) g_s3tc = 0;
    w64_log("[gl-es] S3TC %s by the driver; DXT textures %s", drv ? "supported" : "not supported",
            g_s3tc ? "passed through (W64_S3TC)" : "decoded to RGBA8");
    return g_s3tc;
}
static int is_dxt(uint32_t f) { return (f >= 0x83F0 && f <= 0x83F3) || (f >= 0x8C4C && f <= 0x8C4F); }
static int dxt_bytes(uint32_t f) { return (f == 0x83F0 || f == 0x83F1 || f == 0x8C4C || f == 0x8C4D) ? 8 : 16; }
static uint32_t pbo_bound(void)
{
    HOST(gi, "glGetIntegerv", void (*)(uint32_t, int32_t *));
    int32_t b = 0;
    gi(0x88EF /* GL_PIXEL_UNPACK_BUFFER_BINDING */, &b);
    return (uint32_t)b;
}
/* Source bytes of an upload: client memory, or mapped from the bound unpack buffer. Returns a
 * pointer valid until unmap_src(). */
static const uint8_t *map_src(const void *data, size_t n, uint32_t *pbo)
{
    *pbo = pbo_bound();
    if (!*pbo) return data;
    HOST(mr, "glMapBufferRange", void *(*)(uint32_t, intptr_t, intptr_t, uint32_t));
    return mr(0x88EC /* GL_PIXEL_UNPACK_BUFFER */, (intptr_t)(uintptr_t)data, (intptr_t)n, 0x1 /* MAP_READ */);
}
static void unmap_src(uint32_t pbo)
{
    if (!pbo) return;
    HOST(um, "glUnmapBuffer", uint8_t (*)(uint32_t));
    HOST(bb, "glBindBuffer", void (*)(uint32_t, uint32_t));
    um(0x88EC);
    bb(0x88EC, 0);
}
static void rebind_pbo(uint32_t pbo)
{
    if (!pbo) return;
    HOST(bb, "glBindBuffer", void (*)(uint32_t, uint32_t));
    bb(0x88EC, pbo);
}
/* pictures handed to the driver: how many, pixels, time to decode them and to pass them on, slowest one */
uint64_t w64_up_n, w64_up_px, w64_up_dec, w64_up_put, w64_up_worst;
static uint64_t g_up_t0, g_up_t1;
static void up_done(int w, int h, int d)
{
    uint64_t t = w64_now_ns();
    w64_up_n++; w64_up_px += (uint64_t)w * (uint64_t)h * (uint64_t)(d > 0 ? d : 1);
    w64_up_dec += g_up_t1 - g_up_t0; w64_up_put += t - g_up_t1;
    if (t - g_up_t0 > w64_up_worst) w64_up_worst = t - g_up_t0;
}
/* decode w x h (x d) of DXT blocks into a tightly packed RGBA8 buffer */
static uint8_t *dxt_decode_(uint32_t fmt, const uint8_t *src, int w, int h, int d);
static uint8_t *dxt_decode(uint32_t fmt, const uint8_t *src, int w, int h, int d)
{
    g_up_t0 = w64_now_ns();
    uint8_t *r = dxt_decode_(fmt, src, w, h, d);
    g_up_t1 = w64_now_ns();
    return r;
}
static __thread uint8_t *t_dxt_keep;           /* memory for the pixels stays for the next picture: new pages cost as much as the work */
static __thread size_t t_dxt_cap;
static void dxt_free(uint8_t *p) { if (p != t_dxt_keep) free(p); }
static uint8_t *dxt_decode_(uint32_t fmt, const uint8_t *src, int w, int h, int d)
{
    int mew_dxt5_decode(uint8_t *dst, const uint8_t *src, int w, int h);        /* dxt5.c */
    static int fast = -1;
    if (fast < 0) fast = getenv("W64_NO_FAST_DXT") == NULL;
    int bw = (w + 3) / 4, bh = (h + 3) / 4, pw = bw * 4, ph = bh * 4, bs = dxt_bytes(fmt), bc3 = fmt == 0x83F3 || fmt == 0x8C4F;
    if (d < 1) d = 1;
    size_t need = (size_t)w * (size_t)h * 4 * (size_t)d;
    if (fast && bc3 && w == pw && h == ph) {
        uint8_t *to = NULL;
        if (need <= 32u << 20) {
            if (need > t_dxt_cap) { free(t_dxt_keep); t_dxt_keep = malloc(need); t_dxt_cap = t_dxt_keep ? need : 0; }
            to = t_dxt_keep;
        } else to = malloc(need);
        int ok = to != NULL;
        for (int z = 0; ok && z < d; z++) ok = mew_dxt5_decode(to + (size_t)z * (size_t)w * (size_t)h * 4, src + (size_t)z * (size_t)bw * (size_t)bh * 16, w, h);
        if (ok) return to;
        dxt_free(to);
    }
    uint8_t *tmp = malloc((size_t)pw * ph * 4);
    uint8_t *out = malloc(need);
    for (int z = 0; z < d; z++) {
        for (int by = 0; by < bh; by++)
            for (int bx = 0; bx < bw; bx++) {
                const uint8_t *b = src + ((size_t)z * bw * bh + (size_t)by * bw + bx) * bs;
                uint8_t *dst = tmp + ((size_t)by * 4 * pw + (size_t)bx * 4) * 4;
                if (bs == 8) bcdec_bc1(b, dst, pw * 4);
                else if (fmt == 0x83F2 || fmt == 0x8C4E) bcdec_bc2(b, dst, pw * 4);
                else bcdec_bc3(b, dst, pw * 4);
            }
        for (int y = 0; y < h; y++)
            memcpy(out + ((size_t)z * h + y) * w * 4, tmp + (size_t)y * pw * 4, (size_t)w * 4);
    }
    free(tmp);
    return out;
}
static void es_glCompressedTexSubImage3D(CPU *c)
{
    if (!w64_gles || has_s3tc() || !is_dxt(AU(8))) DESKTOP("glCompressedTexSubImage3D");
    HOST(p, "glTexSubImage3D", void (*)(uint32_t, int32_t, int32_t, int32_t, int32_t, int32_t, int32_t, int32_t, uint32_t, uint32_t, const void *));
    uint32_t tgt = AU(0), fmt = AU(8);
    int32_t lvl = AI(1), x = AI(2), y = AI(3), z = AI(4), w = AI(5), h = AI(6), d = AI(7), size = AI(9);
    uint32_t pbo;
    const uint8_t *src = map_src(AP(10), (size_t)size, &pbo);
    if (!src) { w64_log("[gl-es] compressed upload: cannot read source"); rebind_pbo(pbo); RETV(); }
    uint8_t *rgba = dxt_decode(fmt, src, w, h, d);
    unmap_src(pbo);
    p(tgt, lvl, x, y, z, w, h, d, 0x1908, 0x1401, rgba);
    up_done(w, h, d);
    rebind_pbo(pbo);
    dxt_free(rgba);
    RETV();
}
static void es_glCompressedTexSubImage2D(CPU *c)
{
    if (!w64_gles || has_s3tc() || !is_dxt(AU(6))) DESKTOP("glCompressedTexSubImage2D");
    HOST(p, "glTexSubImage2D", void (*)(uint32_t, int32_t, int32_t, int32_t, int32_t, int32_t, uint32_t, uint32_t, const void *));
    uint32_t tgt = AU(0), fmt = AU(6);
    int32_t lvl = AI(1), x = AI(2), y = AI(3), w = AI(4), h = AI(5), size = AI(7);
    uint32_t pbo;
    const uint8_t *src = map_src(AP(8), (size_t)size, &pbo);
    if (!src) { rebind_pbo(pbo); RETV(); }
    uint8_t *rgba = dxt_decode(fmt, src, w, h, 1);
    unmap_src(pbo);
    p(tgt, lvl, x, y, w, h, 0x1908, 0x1401, rgba);
    up_done(w, h, 1);
    rebind_pbo(pbo);
    dxt_free(rgba);
    RETV();
}
static void es_glCompressedTexImage2D(CPU *c)
{
    if (!w64_gles || has_s3tc() || !is_dxt(AU(2))) DESKTOP("glCompressedTexImage2D");
    HOST(p, "glTexImage2D", void (*)(uint32_t, int32_t, int32_t, int32_t, int32_t, int32_t, uint32_t, uint32_t, const void *));
    uint32_t tgt = AU(0), fmt = AU(2);
    int32_t lvl = AI(1), w = AI(3), h = AI(4), size = AI(6);
    uint32_t pbo;
    const uint8_t *src = AP(7) || pbo_bound() ? map_src(AP(7), (size_t)size, &pbo) : NULL;
    uint8_t *rgba = src ? dxt_decode(fmt, src, w, h, 1) : NULL;
    if (src) unmap_src(pbo);
    p(tgt, lvl, 0x8058, w, h, 0, 0x1908, 0x1401, rgba);
    if (src) rebind_pbo(pbo);
    dxt_free(rgba);
    RETV();
}
static void es_glCompressedTexImage3D(CPU *c)
{
    if (!w64_gles || has_s3tc() || !is_dxt(AU(2))) DESKTOP("glCompressedTexImage3D");
    HOST(p, "glTexImage3D", void (*)(uint32_t, int32_t, int32_t, int32_t, int32_t, int32_t, int32_t, uint32_t, uint32_t, const void *));
    uint32_t tgt = AU(0), fmt = AU(2);
    int32_t lvl = AI(1), w = AI(3), h = AI(4), d = AI(5), size = AI(7);
    uint32_t pbo;
    const uint8_t *src = AP(8) || pbo_bound() ? map_src(AP(8), (size_t)size, &pbo) : NULL;
    uint8_t *rgba = src ? dxt_decode(fmt, src, w, h, d) : NULL;
    if (src) unmap_src(pbo);
    p(tgt, lvl, 0x8058, w, h, d, 0, 0x1908, 0x1401, rgba);
    if (src) rebind_pbo(pbo);
    dxt_free(rgba);
    RETV();
}
static void es_glTexStorage3D(CPU *c)
{
    if (!w64_gles || has_s3tc() || !is_dxt(AU(2))) DESKTOP("glTexStorage3D");
    HOST(p, "glTexStorage3D", void (*)(uint32_t, int32_t, uint32_t, int32_t, int32_t, int32_t));
    w64_log("[gl-es] glTexStorage3D DXT %#x %dx%dx%d -> RGBA8", AU(2), AI(3), AI(4), AI(5));
    p(AU(0), AI(1), 0x8058, AI(3), AI(4), AI(5));
    RETV();
}
static void es_glTexStorage2D(CPU *c)
{
    if (!w64_gles || has_s3tc() || !is_dxt(AU(2))) DESKTOP("glTexStorage2D");
    HOST(p, "glTexStorage2D", void (*)(uint32_t, int32_t, uint32_t, int32_t, int32_t));
    p(AU(0), AI(1), 0x8058, AI(3), AI(4));
    RETV();
}

/* ---------------------------------------------------------------- ES float/FBO caps */
static int g_caps_done, g_cbuf_float, g_cbuf_half, g_float_lin;
static int g_msaa_seen;
static uint32_t g_draw_fb, g_read_fb;

static void init_es_caps(void)
{
    if (g_caps_done) return;
    HOST(gi, "glGetIntegerv", void (*)(uint32_t, int32_t *));
    HOST(gs, "glGetStringi", const char *(*)(uint32_t, uint32_t));
    int32_t n = 0;
    gi(0x821D /* GL_NUM_EXTENSIONS */, &n);
    for (int32_t i = 0; i < n; i++) {
        const char *e = gs(0x1F03, (uint32_t)i);
        if (!e) continue;
        if (!strcmp(e, "GL_EXT_color_buffer_float")) g_cbuf_float = 1;
        else if (!strcmp(e, "GL_EXT_color_buffer_half_float")) g_cbuf_half = 1;
        else if (!strcmp(e, "GL_OES_texture_float_linear")) g_float_lin = 1;
    }
    g_caps_done = 1;
    w64_log("[gl-es] caps: cbuf_float=%d cbuf_half=%d float_linear=%d", g_cbuf_float, g_cbuf_half, g_float_lin);
}

static void es_glBindFramebuffer(CPU *c)
{
    if (!w64_gles) DESKTOP("glBindFramebuffer");
    HOST(p, "glBindFramebuffer", void (*)(uint32_t, uint32_t));
    uint32_t tgt = AU(0), fb = AU(1);
    if (tgt == 0x8D40 /* GL_FRAMEBUFFER */) { g_draw_fb = fb; g_read_fb = fb; }
    else if (tgt == 0x8CA9 /* GL_DRAW_FRAMEBUFFER */) g_draw_fb = fb;
    else if (tgt == 0x8CA8 /* GL_READ_FRAMEBUFFER */) g_read_fb = fb;
    p(tgt, fb);
    RETV();
}

/* SPIRV-Cross renames `uniform sampler2D noise` -> `_noise` in 6 shaders (including Caves godrays
 * and global noise_and_vignette) to avoid colliding with legacy GLSL/local `noise`. */
static void es_glGetUniformLocation(CPU *c)
{
    if (!w64_gles) DESKTOP("glGetUniformLocation");
    HOST(p, "glGetUniformLocation", int32_t (*)(uint32_t, const char *));
    uint32_t prog = AU(0);
    const char *name = AS(1);
    int32_t loc = p(prog, name);
    if (loc < 0 && name && !strcmp(name, "noise")) loc = p(prog, "_noise");
    RET((uint32_t)loc);
}

static uint32_t es_rb_fmt(uint32_t ifmt)
{
    init_es_caps();
    if (ifmt == 0x881A /* RGBA16F */ && !g_cbuf_float && !g_cbuf_half) return 0x8058;
    if (ifmt == 0x8814 /* RGBA32F */ && !g_cbuf_float) return g_cbuf_half ? 0x881A : 0x8058;
    if (ifmt == 0x881B /* RGB16F */) return (g_cbuf_float || g_cbuf_half) ? 0x881A : 0x8058;
    if (ifmt == 0x8815 /* RGB32F */) return g_cbuf_float ? 0x8814 : (g_cbuf_half ? 0x881A : 0x8058);
    return ifmt;
}

static void es_glRenderbufferStorage(CPU *c)
{
    if (!w64_gles) DESKTOP("glRenderbufferStorage");
    HOST(p, "glRenderbufferStorage", void (*)(uint32_t, uint32_t, int32_t, int32_t));
    p(AU(0), es_rb_fmt(AU(1)), AI(2), AI(3));
    RETV();
}

static void es_glRenderbufferStorageMultisample(CPU *c)
{
    if (!w64_gles) DESKTOP("glRenderbufferStorageMultisample");
    HOST(p, "glRenderbufferStorageMultisample", void (*)(uint32_t, int32_t, uint32_t, int32_t, int32_t));
    HOST(gi, "glGetInternalformativ", void (*)(uint32_t, uint32_t, uint32_t, int32_t, int32_t *));
    int32_t samples = AI(1);
    uint32_t ifmt = es_rb_fmt(AU(2));
    if (samples > 0) {
        g_msaa_seen = 1;
        if (gi) {
            int32_t max_s = 0;
            gi(0x8D41 /* GL_RENDERBUFFER */, ifmt, 0x80A9 /* GL_SAMPLES */, 1, &max_s);
            if (samples > max_s) samples = max_s;
        }
    }
    p(AU(0), samples, ifmt, AI(3), AI(4));
    RETV();
}

/* ---------------------------------------------------------------- blits */
/* ES rejects depth/stencil bits in a blit whose buffers differ in format (the window surface
 * usually has none) where desktop GL ignores them; log the rest once. */
static void es_glBlitFramebuffer(CPU *c)
{
    if (!w64_gles) DESKTOP("glBlitFramebuffer");
    HOST(p, "glBlitFramebuffer", void (*)(int32_t, int32_t, int32_t, int32_t, int32_t, int32_t, int32_t, int32_t, uint32_t, uint32_t));
    uint32_t mask = AU(8), filter = AU(9);
    int32_t drawfb = (int32_t)g_draw_fb, readfb = (int32_t)g_read_fb;
    if (drawfb == 0 || readfb == 0) mask &= 0x4000;          /* default framebuffer: colour only */
    if (filter == 0x2601 && (mask & 0x500)) filter = 0x2600; /* LINEAR not allowed for depth/stencil */
    /* Fast path: when MSAA is off (standard on Android) or rects match, avoid glGetError() stalls */
    int need_check = g_msaa_seen && readfb != 0 && mask == 0x4000 &&
                     (AI(0) != AI(4) || AI(1) != AI(5) || AI(2) != AI(6) || AI(3) != AI(7));
    if (!need_check) {
        p(AI(0), AI(1), AI(2), AI(3), AI(4), AI(5), AI(6), AI(7), mask, filter);
        RETV();
    }
    HOST(ge, "glGetError", uint32_t (*)(void));
    ge();
    p(AI(0), AI(1), AI(2), AI(3), AI(4), AI(5), AI(6), AI(7), mask, filter);
    uint32_t e = ge();
    if (e == 0x502 && mask == 0x4000) {
        /* multisampled source: ES resolves only between identical rectangles. Resolve into a
         * single-sample colour buffer first, then copy with offset/scale from there. */
        HOST(gf, "glGenFramebuffers", void (*)(int32_t, uint32_t *));
        HOST(gr, "glGenRenderbuffers", void (*)(int32_t, uint32_t *));
        HOST(br, "glBindRenderbuffer", void (*)(uint32_t, uint32_t));
        HOST(rs, "glRenderbufferStorage", void (*)(uint32_t, uint32_t, int32_t, int32_t));
        HOST(bf, "glBindFramebuffer", void (*)(uint32_t, uint32_t));
        HOST(fr, "glFramebufferRenderbuffer", void (*)(uint32_t, uint32_t, uint32_t, uint32_t));
        static uint32_t tfb, trb;
        static int32_t tw, th;
        int32_t x1 = AI(0) > AI(2) ? AI(0) : AI(2), y1 = AI(1) > AI(3) ? AI(1) : AI(3);
        if (!tfb) { gf(1, &tfb); gr(1, &trb); }
        if (x1 > tw || y1 > th) {
            tw = x1 > tw ? x1 : tw; th = y1 > th ? y1 : th;
            br(0x8D41, trb);
            rs(0x8D41, 0x8058 /* RGBA8 */, tw, th);
            bf(0x8CA9, tfb);
            fr(0x8CA9, 0x8CE0, 0x8D41, trb);
        }
        bf(0x8CA9 /* DRAW_FRAMEBUFFER */, tfb);
        p(AI(0), AI(1), AI(2), AI(3), AI(0), AI(1), AI(2), AI(3), 0x4000, 0x2600);
        bf(0x8CA8 /* READ_FRAMEBUFFER */, tfb);
        bf(0x8CA9, (uint32_t)drawfb);
        p(AI(0), AI(1), AI(2), AI(3), AI(4), AI(5), AI(6), AI(7), 0x4000, filter);
        bf(0x8CA8, (uint32_t)readfb);
        e = ge();
    }
    static int logged;
    if (e && logged++ < 5)
        w64_log("[gl-es] glBlitFramebuffer read %d draw %d src %d,%d-%d,%d dst %d,%d-%d,%d mask %#x filter %#x -> %#x",
                readfb, drawfb, AI(0), AI(1), AI(2), AI(3), AI(4), AI(5), AI(6), AI(7), mask, filter, e);
    RETV();
}

/* ---------------------------------------------------------------- textures */
static void swap_rb(uint8_t *p, size_t npx) { for (size_t i = 0; i < npx; i++) { uint8_t t = p[4 * i]; p[4 * i] = p[4 * i + 2]; p[4 * i + 2] = t; } }

/* internalformat/format/type -> ES-valid; returns 1 if BGRA data must be swizzled */
static int es_tex_fix(int32_t *ifmt, uint32_t *fmt, uint32_t *type, int has_data)
{
    int sw = 0;
    init_es_caps();
    if (is_dxt((uint32_t)*ifmt) && !has_s3tc()) { *ifmt = 0x8058; *fmt = 0x1908; *type = 0x1401; }
    if (*fmt == 0x80E1 /* BGRA */) { *fmt = 0x1908; sw = 1; }
    if (*type == 0x8367 /* UNSIGNED_INT_8_8_8_8_REV */) *type = 0x1401;
    switch (*ifmt) {
    case 0x1903: /* RED */ *ifmt = *type == 0x1406 ? 0x822E /* R32F */ : 0x8229; /* R8 */ break;
    case 0x8227: /* RG */ *ifmt = *type == 0x1406 ? 0x8230 : 0x822B; break;
    case 0x1907: /* RGB */ if (*type == 0x1406) *ifmt = 0x8815; /* RGB32F */ break;
    case 0x1908: /* RGBA */ if (*type == 0x1406) *ifmt = 0x8814; /* RGBA32F */ else if (*type == 0x140B) *ifmt = 0x881A; break;
    case 0x881A: /* RGBA16F: Caves/HDR FBOs pass type=GL_UNSIGNED_BYTE + NULL, illegal in ES (0x502 -> 0x506 FBO crash on Mali!) */
        *fmt = 0x1908;
        if (g_cbuf_float || g_cbuf_half) {
            if (*type != 0x140B && *type != 0x1406) *type = 0x140B; /* GL_HALF_FLOAT */
        } else if (!has_data) {
            *ifmt = 0x8058; *type = 0x1401;
        } else {
            if (*type != 0x140B && *type != 0x1406) *type = 0x140B;
        }
        break;
    case 0x8814: /* RGBA32F: ground_lighting uses 12x12 RGBA32F with GL_LINEAR (incomplete without OES_texture_float_linear) */
        *fmt = 0x1908;
        if (*type != 0x1406) *type = 0x1406; /* GL_FLOAT */
        if (!g_float_lin) *ifmt = 0x881A;    /* RGBA16F accepts GL_FLOAT upload and is linearly filterable in core ES 3.0 */
        break;
    case 0x881B: /* RGB16F: not color-renderable in ES */
        if (!has_data) {
            *fmt = 0x1908;
            if (g_cbuf_float || g_cbuf_half) { *ifmt = 0x881A; if (*type != 0x140B && *type != 0x1406) *type = 0x140B; }
            else { *ifmt = 0x8058; *type = 0x1401; }
        } else if (*type != 0x140B && *type != 0x1406) *type = 0x140B;
        break;
    case 0x8815: /* RGB32F */
        if (*type != 0x1406) *type = 0x1406;
        if (!g_float_lin) *ifmt = 0x881B;
        break;
    case 0x822D: /* R16F */ case 0x822F: /* RG16F */
        if (*type != 0x140B && *type != 0x1406) *type = 0x140B;
        break;
    case 0x822E: /* R32F */ case 0x8230: /* RG32F */
        if (*type != 0x1406) *type = 0x1406;
        break;
    case 0x1902: /* DEPTH_COMPONENT */ *ifmt = *type == 0x1406 ? 0x8CAC /* DEPTH32F */ : 0x81A6; /* DEPTH24 */
                 if (*type == 0x1401) *type = 0x1405; break;
    case 0x81A5: /* DEPTH_COMPONENT16 */ if (*type == 0x1406) *ifmt = 0x8CAC; break;
    case 0x81A7: /* DEPTH_COMPONENT32 */ *ifmt = 0x8CAC; *type = 0x1406; break;
    case 0x84F9: /* DEPTH_STENCIL */ *ifmt = 0x88F0; /* DEPTH24_STENCIL8 */ *type = 0x84FA; break;
    case 0x8058: /* RGBA8 */ if (*type != 0x1401) *type = 0x1401; break;
    case 0x8051: /* RGB8 */ break;
    case 0x8C41: /* SRGB8 */ case 0x8C43: /* SRGB8_ALPHA8 */ break;
    }
    if (*ifmt == 0x88F0) { *fmt = 0x84F9; *type = 0x84FA; }
    if (*ifmt == 0x81A6 || *ifmt == 0x81A5 || *ifmt == 0x8CAC) *fmt = 0x1902;
    return sw;
}
static void log_tex_once(const char *fn, int32_t ifmt, uint32_t fmt, uint32_t type)
{
    static uint64_t seen[64];
    static int n;
    uint64_t k = ((uint64_t)(uint32_t)ifmt << 32) ^ ((uint64_t)fmt << 16) ^ type;
    for (int i = 0; i < n; i++) if (seen[i] == k) return;
    if (n < 64) seen[n++] = k;
    w64_log("[gl-es] %s internal %#x format %#x type %#x", fn, ifmt, fmt, type);
}
static void es_glTexImage2D(CPU *c)
{
    if (!w64_gles) DESKTOP("glTexImage2D");
    HOST(p, "glTexImage2D", void (*)(uint32_t, int32_t, int32_t, int32_t, int32_t, int32_t, uint32_t, uint32_t, const void *));
    uint32_t tgt = AU(0), fmt = AU(6), type = AU(7);
    int32_t lvl = AI(1), ifmt = AI(2), w = AI(3), h = AI(4), b = AI(5);
    const void *data = AP(8);
    log_tex_once("glTexImage2D", ifmt, fmt, type);
    int sw = es_tex_fix(&ifmt, &fmt, &type, data != NULL);
    if (sw && data && type == 0x1401 && !pbo_bound()) {
        size_t n = (size_t)w * (size_t)h;
        uint8_t *t = malloc(n * 4);
        memcpy(t, data, n * 4);
        swap_rb(t, n);
        p(tgt, lvl, ifmt, w, h, b, fmt, type, t);
        free(t);
    } else p(tgt, lvl, ifmt, w, h, b, fmt, type, data);
    RETV();
}
static void es_glTexSubImage2D(CPU *c)
{
    if (!w64_gles) DESKTOP("glTexSubImage2D");
    HOST(p, "glTexSubImage2D", void (*)(uint32_t, int32_t, int32_t, int32_t, int32_t, int32_t, uint32_t, uint32_t, const void *));
    uint32_t tgt = AU(0), fmt = AU(6), type = AU(7);
    int32_t lvl = AI(1), x = AI(2), y = AI(3), w = AI(4), h = AI(5), dummy = 0;
    const void *data = AP(8);
    int sw = es_tex_fix(&dummy, &fmt, &type, data != NULL);
    if (sw && data && type == 0x1401 && !pbo_bound()) {
        size_t n = (size_t)w * (size_t)h;
        uint8_t *t = malloc(n * 4);
        memcpy(t, data, n * 4);
        swap_rb(t, n);
        p(tgt, lvl, x, y, w, h, fmt, type, t);
        free(t);
    } else p(tgt, lvl, x, y, w, h, fmt, type, data);
    RETV();
}
static void es_glTexImage3D(CPU *c)
{
    if (!w64_gles) DESKTOP("glTexImage3D");
    HOST(p, "glTexImage3D", void (*)(uint32_t, int32_t, int32_t, int32_t, int32_t, int32_t, int32_t, uint32_t, uint32_t, const void *));
    uint32_t tgt = AU(0), fmt = AU(7), type = AU(8);
    int32_t lvl = AI(1), ifmt = AI(2), w = AI(3), h = AI(4), d = AI(5), b = AI(6);
    const void *data = AP(9);
    log_tex_once("glTexImage3D", ifmt, fmt, type);
    if (getenv("W64_TEXLOG")) w64_log("[gl-es] glTexImage3D %dx%dx%d internal %#x", w, h, d, ifmt);
    int sw = es_tex_fix(&ifmt, &fmt, &type, data != NULL);
    if (sw && data && type == 0x1401 && !pbo_bound()) {
        size_t n = (size_t)w * (size_t)h * (size_t)d;
        uint8_t *t = malloc(n * 4);
        memcpy(t, data, n * 4);
        swap_rb(t, n);
        p(tgt, lvl, ifmt, w, h, d, b, fmt, type, t);
        free(t);
    } else p(tgt, lvl, ifmt, w, h, d, b, fmt, type, data);
    RETV();
}
static void es_glTexSubImage3D(CPU *c)
{
    if (!w64_gles) DESKTOP("glTexSubImage3D");
    HOST(p, "glTexSubImage3D", void (*)(uint32_t, int32_t, int32_t, int32_t, int32_t, int32_t, int32_t, int32_t, uint32_t, uint32_t, const void *));
    uint32_t tgt = AU(0), fmt = AU(8), type = AU(9);
    int32_t lvl = AI(1), x = AI(2), y = AI(3), z = AI(4), w = AI(5), h = AI(6), d = AI(7), dummy = 0;
    const void *data = AP(10);
    int sw = es_tex_fix(&dummy, &fmt, &type, data != NULL);
    if (sw && data && type == 0x1401 && !pbo_bound()) {
        size_t n = (size_t)w * (size_t)h * (size_t)d;
        uint8_t *t = malloc(n * 4);
        memcpy(t, data, n * 4);
        swap_rb(t, n);
        p(tgt, lvl, x, y, z, w, h, d, fmt, type, t);
        free(t);
    } else p(tgt, lvl, x, y, z, w, h, d, fmt, type, data);
    RETV();
}
static void es_glTexParameteri(CPU *c)
{
    if (!w64_gles) DESKTOP("glTexParameteri");
    HOST(p, "glTexParameteri", void (*)(uint32_t, uint32_t, int32_t));
    uint32_t pn = AU(1);
    int32_t v = AI(2);
    if (v == 0x2900 /* GL_CLAMP */) v = 0x812F;
    if (pn == 0x8501 /* TEXTURE_LOD_BIAS */) RETV();
    p(AU(0), pn, v);
    RETV();
}

/* W64_GLSTAT=1: glCopyTexSubImage2D calls and copied pixels per frame (5 s averages) */
uint64_t w64_frame_count(void);
static void es_glCopyTexSubImage2D(CPU *c)
{
    HOST(p, "glCopyTexSubImage2D", void (*)(uint32_t, int32_t, int32_t, int32_t, int32_t, int32_t, int32_t, int32_t));
    static int stat = -1;
    if (stat < 0) stat = getenv("W64_GLSTAT") != NULL;
    int32_t w = AI(6), h = AI(7);
    if (stat) {
        static uint64_t n, px, f0, maxw, maxh;
        uint64_t f = w64_frame_count();
        if (!f0) f0 = f;
        n++; px += (uint64_t)w * (uint64_t)h;
        if ((uint64_t)w * h > maxw * maxh) { maxw = (uint64_t)w; maxh = (uint64_t)h; }
        if (f - f0 >= 300) {
            w64_log("[glstat] glCopyTexSubImage2D %.1f calls/frame, %.2f Mpx/frame, largest %llux%llu",
                    (double)n / (double)(f - f0), (double)px / 1e6 / (double)(f - f0), (unsigned long long)maxw, (unsigned long long)maxh);
            n = px = maxw = maxh = 0; f0 = f;
        }
    }
    p(AU(0), AI(1), AI(2), AI(3), AI(4), AI(5), w, h);
    RETV();
}

/*
 * Mali (and strict GLES 3.2 drivers) can reject glTexBuffer/glTexBufferRange when:
 *   1. `buf` is a bare glGenBuffers() name that has never been bound yet (0x502), OR
 *   2. `buf` has no backing data store yet (GL_BUFFER_SIZE == 0): Mewgenics calls
 *      glTexBuffer(GL_TEXTURE_BUFFER, GL_R32F, buf) BEFORE glBufferData(GL_TEXTURE_BUFFER, ...),
 *      and older Mali Bifrost/Valhall drivers (e.g. Mali-G52 r18p0) validate glTexBuffer
 *      through glTexBufferRange(0, buffer_size) -> GL_INVALID_VALUE (0x501) when size == 0,
 *      leaving `bitmap_atlas_info` completely detached (washing every bitmap sprite white!).
 *   3. Later glBufferData(GL_TEXTURE_BUFFER, ...) reallocates `buf` without re-calling
 *      glTexBuffer, which can leave older Mali TBO descriptors pointing at the old/0-byte store.
 *
 * IMPORTANT (Issue #10): Keep steady-state glTexBuffer/glBindBuffer/glBufferData completely
 * free of glGetError() stalls via an O(1) bitset + TBO-only target checks.
 */
#define TEXBUF_SEEN_MAX 65536u
static uint64_t g_texbuf_seen[TEXBUF_SEEN_MAX / 64u];

typedef struct {
    uint32_t tex;
    uint32_t ifmt;
    uint32_t buf;
} tbo_link_t;
#define TBO_LINK_MAX 16
#define TBO_TEX_UNITS 32
static tbo_link_t g_tbo_links[TBO_LINK_MAX];
static int g_tbo_link_count;
static uint32_t g_bound_tbo_buf;
static uint32_t g_active_tex_unit;
static uint32_t g_bound_tbo_tex[TBO_TEX_UNITS];
static int g_tbo_reattach_needed = -1; /* 1 on ARM Mali or after glTexBuffer 0x501/0x502, 0 on Adreno */

static int es_needs_tbo_reattach(void)
{
    if (g_tbo_reattach_needed >= 0) return g_tbo_reattach_needed;
    HOST(gs, "glGetString", const char *(*)(uint32_t));
    const char *r = gs ? gs(0x1F01 /* GL_RENDERER */) : NULL;
    g_tbo_reattach_needed = (r && (strstr(r, "Mali") || strstr(r, "MALI") || strstr(r, "mali"))) ? 1 : 0;
    return g_tbo_reattach_needed;
}

static inline int texbuf_is_seen(uint32_t buf)
{
    return buf == 0 || (buf < TEXBUF_SEEN_MAX && ((g_texbuf_seen[buf >> 6] >> (buf & 63u)) & 1ull));
}

static inline void texbuf_mark_seen(uint32_t buf)
{
    if (buf > 0 && buf < TEXBUF_SEEN_MAX)
        g_texbuf_seen[buf >> 6] |= (1ull << (buf & 63u));
}

static void tbo_link_record(uint32_t tex, uint32_t ifmt, uint32_t buf)
{
    if (!tex) return;
    for (int i = 0; i < g_tbo_link_count; i++) {
        if (g_tbo_links[i].tex == tex) {
            if (!buf) {
                g_tbo_links[i] = g_tbo_links[--g_tbo_link_count];
            } else {
                g_tbo_links[i].ifmt = ifmt;
                g_tbo_links[i].buf = buf;
            }
            return;
        }
    }
    if (buf && g_tbo_link_count < TBO_LINK_MAX) {
        g_tbo_links[g_tbo_link_count].tex = tex;
        g_tbo_links[g_tbo_link_count].ifmt = ifmt;
        g_tbo_links[g_tbo_link_count].buf = buf;
        g_tbo_link_count++;
    }
}

static void (*resolve_glTexBuffer(void))(uint32_t, uint32_t, uint32_t)
{
    static void (*p)(uint32_t, uint32_t, uint32_t);
    if (!p) p = (void (*)(uint32_t, uint32_t, uint32_t))gl_host_proc("glTexBuffer");
    if (!p) p = (void (*)(uint32_t, uint32_t, uint32_t))gl_host_proc("glTexBufferEXT");
    if (!p) p = (void (*)(uint32_t, uint32_t, uint32_t))gl_host_proc("glTexBufferOES");
    return p;
}

static void es_glBindBuffer(CPU *c)
{
    if (!w64_gles) DESKTOP("glBindBuffer");
    HOST(p, "glBindBuffer", void (*)(uint32_t, uint32_t));
    uint32_t tgt = AU(0), buf = AU(1);
    if (tgt == 0x8C2A /* GL_TEXTURE_BUFFER */) g_bound_tbo_buf = buf;
    if (p) p(tgt, buf);
    RETV();
}

static void es_glActiveTexture(CPU *c)
{
    if (!w64_gles) DESKTOP("glActiveTexture");
    HOST(p, "glActiveTexture", void (*)(uint32_t));
    uint32_t unit = AU(0);
    if (unit >= 0x84C0u /* GL_TEXTURE0 */ && unit < 0x84C0u + TBO_TEX_UNITS)
        g_active_tex_unit = unit - 0x84C0u;
    if (p) p(unit);
    RETV();
}

static void es_glBindTexture(CPU *c)
{
    if (!w64_gles) DESKTOP("glBindTexture");
    HOST(p, "glBindTexture", void (*)(uint32_t, uint32_t));
    uint32_t tgt = AU(0), tex = AU(1);
    if (tgt == 0x8C2A /* GL_TEXTURE_BUFFER */ && g_active_tex_unit < TBO_TEX_UNITS)
        g_bound_tbo_tex[g_active_tex_unit] = tex;
    if (p) p(tgt, tex);
    RETV();
}

static void es_glDeleteTextures(CPU *c)
{
    if (!w64_gles) DESKTOP("glDeleteTextures");
    int32_t n = (int32_t)A(0);
    const uint32_t *texs = (const uint32_t *)(uintptr_t)A(1);
    if (n > 0 && texs) {
        for (int32_t i = 0; i < n; i++) {
            uint32_t t = texs[i];
            if (!t) continue;
            for (uint32_t u = 0; u < TBO_TEX_UNITS; u++) {
                if (g_bound_tbo_tex[u] == t) g_bound_tbo_tex[u] = 0;
            }
            for (int j = 0; j < g_tbo_link_count; ) {
                if (g_tbo_links[j].tex == t)
                    g_tbo_links[j] = g_tbo_links[--g_tbo_link_count];
                else
                    j++;
            }
        }
    }
    HOST(p, "glDeleteTextures", void (*)(int32_t, const uint32_t *));
    if (p) p(n, texs);
    RETV();
}

static void es_glDeleteBuffers(CPU *c)
{
    if (!w64_gles) DESKTOP("glDeleteBuffers");
    int32_t n = (int32_t)A(0);
    const uint32_t *bufs = (const uint32_t *)(uintptr_t)A(1);
    if (n > 0 && bufs) {
        for (int32_t i = 0; i < n; i++) {
            uint32_t b = bufs[i];
            if (!b) continue;
            if (b < TEXBUF_SEEN_MAX)
                g_texbuf_seen[b >> 6] &= ~(1ull << (b & 63u));
            if (g_bound_tbo_buf == b) g_bound_tbo_buf = 0;
            for (int j = 0; j < g_tbo_link_count; ) {
                if (g_tbo_links[j].buf == b)
                    g_tbo_links[j] = g_tbo_links[--g_tbo_link_count];
                else
                    j++;
            }
        }
    }
    HOST(p, "glDeleteBuffers", void (*)(int32_t, const uint32_t *));
    if (p) p(n, bufs);
    RETV();
}

/* Ensure `buf` is materialized as a real GL buffer object AND has non-zero backing storage.
 * Returns 1 if it materialized the buffer or seeded initial storage (worth retrying glTexBuffer). */
static int es_prepare_tex_buffer(uint32_t buf, int32_t *out_old_sz)
{
    if (out_old_sz) *out_old_sz = -1;
    if (!buf) return 0;
    HOST(is_buf, "glIsBuffer", uint8_t (*)(uint32_t));
    HOST(bind_buf, "glBindBuffer", void (*)(uint32_t, uint32_t));
    HOST(get_int, "glGetIntegerv", void (*)(uint32_t, int32_t *));
    HOST(get_bp, "glGetBufferParameteriv", void (*)(uint32_t, uint32_t, int32_t *));
    HOST(buf_data, "glBufferData", void (*)(uint32_t, intptr_t, const void *, uint32_t));
    if (!is_buf || !bind_buf || !get_int) return 0;
    int was_buf = is_buf(buf) != 0;
    int32_t old_ab = 0;
    get_int(0x8894 /* GL_ARRAY_BUFFER_BINDING */, &old_ab);
    bind_buf(0x8892 /* GL_ARRAY_BUFFER */, buf);
    int32_t sz = 0;
    if (get_bp) get_bp(0x8892, 0x8764 /* GL_BUFFER_SIZE */, &sz);
    if (out_old_sz) *out_old_sz = sz;
    int seeded = 0;
    if (sz <= 0 && buf_data) {
        static const float zero4[4] = { 0.f, 0.f, 0.f, 0.f };
        buf_data(0x8892, (intptr_t)sizeof(zero4), zero4, 0x88E8 /* GL_DYNAMIC_DRAW */);
        seeded = 1;
    }
    bind_buf(0x8892 /* GL_ARRAY_BUFFER */, (uint32_t)old_ab);
    return (!was_buf || seeded) ? 1 : 0;
}

static void es_glBufferData(CPU *c)
{
    if (!w64_gles) DESKTOP("glBufferData");
    HOST(p, "glBufferData", void (*)(uint32_t, intptr_t, const void *, uint32_t));
    uint32_t tgt = AU(0), usage = AU(3);
    intptr_t size = (intptr_t)A(1);
    const void *data = AP(2);
    if (p) p(tgt, size, data, usage);
    if (tgt != 0x8C2A /* GL_TEXTURE_BUFFER */ || !g_bound_tbo_buf || size <= 0 ||
        g_tbo_link_count == 0 || !es_needs_tbo_reattach())
        RETV();
    void (*tb)(uint32_t, uint32_t, uint32_t) = resolve_glTexBuffer();
    HOST(bt, "glBindTexture", void (*)(uint32_t, uint32_t));
    if (!tb || !bt) RETV();
    uint32_t prev_tex = (g_active_tex_unit < TBO_TEX_UNITS) ? g_bound_tbo_tex[g_active_tex_unit] : 0;
    static int reattach_logged = 0;
    HOST(ge, "glGetError", uint32_t (*)(void));
    for (int i = 0; i < g_tbo_link_count; i++) {
        if (g_tbo_links[i].buf != g_bound_tbo_buf) continue;
        if (g_tbo_links[i].tex != prev_tex) bt(0x8C2A, g_tbo_links[i].tex);
        if (reattach_logged < 8 && ge) while (ge() != 0) {}
        tb(0x8C2A, g_tbo_links[i].ifmt, g_tbo_links[i].buf);
        if (reattach_logged < 8) {
            uint32_t err = ge ? ge() : 0;
            if (err == 0) texbuf_mark_seen(g_tbo_links[i].buf);
            w64_log("[gl-es] glBufferData(TBO buf=%u, sz=%ld) -> re-attached tex=%u ifmt=%#x unit=%u prev=%u err=%#x",
                    g_tbo_links[i].buf, (long)size, g_tbo_links[i].tex, g_tbo_links[i].ifmt,
                    g_active_tex_unit, prev_tex, err);
            reattach_logged++;
        }
        if (g_tbo_links[i].tex != prev_tex) bt(0x8C2A, prev_tex);
    }
    RETV();
}

/* The game keeps all its shapes in one 80 MB vertex buffer and one 32 MB index buffer and adds a few hundred bytes whenever
 * something is drawn for the first time. Adreno's glBufferSubData copies the whole buffer if the GPU still uses it: 37 ms for
 * 160 bytes (OnePlus 12), a visible stutter every few seconds in the house. So large buffers are written through a small
 * staging buffer and a copy on the GPU, which keeps the order of GL commands and leaves the rest of the buffer alone.
 * The staging buffer is a new one each time: with a single one, given a new store for every write, the driver of the
 * Adreno 740 copies from the wrong store now and then, and drawings come out broken (found by MewDroid Duo, 0.6.0).
 * W64_SUBCOPY=<bytes>: smallest buffer it is used for (default 1 MB, 0 = never). */
static void es_glBufferSubData(CPU *c)
{
    if (!w64_gles) DESKTOP("glBufferSubData");
    HOST(p, "glBufferSubData", void (*)(uint32_t, intptr_t, intptr_t, const void *));
    HOST(size_of, "glGetBufferParameteri64v", void (*)(uint32_t, uint32_t, int64_t *));
    HOST(gen, "glGenBuffers", void (*)(int32_t, uint32_t *));
    HOST(del, "glDeleteBuffers", void (*)(int32_t, const uint32_t *));
    HOST(bind, "glBindBuffer", void (*)(uint32_t, uint32_t));
    HOST(data, "glBufferData", void (*)(uint32_t, intptr_t, const void *, uint32_t));
    HOST(copy, "glCopyBufferSubData", void (*)(uint32_t, uint32_t, intptr_t, intptr_t, intptr_t));
    HOST(get, "glGetIntegerv", void (*)(uint32_t, int32_t *));
    uint32_t tgt = AU(0);
    intptr_t off = (intptr_t)A(1), n = (intptr_t)A(2);
    const void *src = AP(3);
    static int64_t min = -1;
    uint32_t stage = 0;
    if (min < 0) { const char *e = getenv("W64_SUBCOPY"); min = e ? atoll(e) : 1000000; }
    int64_t total = 0;
    if (min > 0 && n > 0 && src && (tgt == 0x8892 /* GL_ARRAY_BUFFER */ || tgt == 0x8893 /* GL_ELEMENT_ARRAY_BUFFER */) &&
        size_of && gen && del && bind && data && copy && get)
        size_of(tgt, 0x8764 /* GL_BUFFER_SIZE */, &total);
    if (total < min || total <= 0 || off < 0 || off + n > total) { p(tgt, off, n, src); RETV(); }
    int32_t old = 0;
    get(0x8F36 /* GL_COPY_READ_BUFFER_BINDING */, &old);
    gen(1, &stage);
    bind(0x8F36, stage);
    data(0x8F36, n, src, 0x88E0 /* GL_STREAM_DRAW */);
    copy(0x8F36, tgt, 0, off, n);
    bind(0x8F36, (uint32_t)old);
    del(1, &stage);        /* the driver keeps the store until the copy is done */
    RETV();
}

static void es_glTexBuffer(CPU *c)
{
    if (!w64_gles) DESKTOP("glTexBuffer");
    void (*p)(uint32_t, uint32_t, uint32_t) = resolve_glTexBuffer();
    uint32_t tgt = AU(0), ifmt = AU(1), buf = AU(2);
    if (p) {
        uint32_t cur_tex = (g_active_tex_unit < TBO_TEX_UNITS) ? g_bound_tbo_tex[g_active_tex_unit] : 0;
        if (!cur_tex) {
            HOST(gi, "glGetIntegerv", void (*)(uint32_t, int32_t *));
            int32_t t = 0;
            if (gi) gi(0x8C2C /* GL_TEXTURE_BINDING_BUFFER */, &t);
            cur_tex = (uint32_t)t;
        }
        tbo_link_record(cur_tex, ifmt, buf);
        if (texbuf_is_seen(buf)) {
            p(tgt, ifmt, buf);
            RETV();
        }
        HOST(ge, "glGetError", uint32_t (*)(void));
        if (ge) while (ge() != 0) {}
        p(tgt, ifmt, buf);
        uint32_t err = ge ? ge() : 0;
        static int logged = 0;
        int32_t old_sz = -1;
        if ((err == 0x501 /* GL_INVALID_VALUE */ || err == 0x502 /* GL_INVALID_OPERATION */) &&
            es_prepare_tex_buffer(buf, &old_sz)) {
            g_tbo_reattach_needed = 1;
            p(tgt, ifmt, buf);
            uint32_t err2 = ge ? ge() : 0;
            if (err2 == 0) texbuf_mark_seen(buf);
            if (logged < 8) {
                w64_log("[gl-es] glTexBuffer(tgt=%#x, ifmt=%#x, buf=%u, tex=%u): err=%#x -> prepared(old_sz=%d), retry err=%#x",
                        tgt, ifmt, buf, cur_tex, err, old_sz, err2);
                logged++;
            }
        } else {
            if (err == 0) texbuf_mark_seen(buf);
            if (logged < 4 || (err && logged < 12)) {
                w64_log("[gl-es] glTexBuffer(tgt=%#x, ifmt=%#x, buf=%u, tex=%u) -> err=%#x",
                        tgt, ifmt, buf, cur_tex, err);
                logged++;
            }
        }
    }
    RETV();
}

static void es_glTexBufferRange(CPU *c)
{
    if (!w64_gles) DESKTOP("glTexBufferRange");
    static void (*p)(uint32_t, uint32_t, uint32_t, intptr_t, intptr_t);
    if (!p) p = (void (*)(uint32_t, uint32_t, uint32_t, intptr_t, intptr_t))gl_host_proc("glTexBufferRange");
    if (!p) p = (void (*)(uint32_t, uint32_t, uint32_t, intptr_t, intptr_t))gl_host_proc("glTexBufferRangeEXT");
    if (!p) p = (void (*)(uint32_t, uint32_t, uint32_t, intptr_t, intptr_t))gl_host_proc("glTexBufferRangeOES");
    uint32_t tgt = AU(0), ifmt = AU(1), buf = AU(2);
    intptr_t off = (intptr_t)A(3), sz = (intptr_t)A(4);
    if (p) {
        if (texbuf_is_seen(buf)) {
            p(tgt, ifmt, buf, off, sz);
            RETV();
        }
        HOST(ge, "glGetError", uint32_t (*)(void));
        if (ge) while (ge() != 0) {}
        p(tgt, ifmt, buf, off, sz);
        uint32_t err = ge ? ge() : 0;
        static int logged = 0;
        int32_t old_sz = -1;
        if ((err == 0x501 /* GL_INVALID_VALUE */ || err == 0x502 /* GL_INVALID_OPERATION */) &&
            es_prepare_tex_buffer(buf, &old_sz)) {
            p(tgt, ifmt, buf, off, sz);
            uint32_t err2 = ge ? ge() : 0;
            if (err2 == 0) texbuf_mark_seen(buf);
            if (logged < 8) {
                w64_log("[gl-es] glTexBufferRange(tgt=%#x, ifmt=%#x, buf=%u, off=%ld, sz=%ld): err=%#x -> prepared(old_sz=%d), retry err=%#x",
                        tgt, ifmt, buf, (long)off, (long)sz, err, old_sz, err2);
                logged++;
            }
        } else {
            if (err == 0) texbuf_mark_seen(buf);
            if (logged < 4 || (err && logged < 12)) {
                w64_log("[gl-es] glTexBufferRange(tgt=%#x, ifmt=%#x, buf=%u, off=%ld, sz=%ld) -> err=%#x",
                        tgt, ifmt, buf, (long)off, (long)sz, err);
                logged++;
            }
        }
    }
    RETV();
}

static const w64_export_t es_exports[] = {
    { "OPENGL32.dll", "glBindFramebuffer", es_glBindFramebuffer },
    { "OPENGL32.dll", "glGetUniformLocation", es_glGetUniformLocation },
    { "OPENGL32.dll", "glRenderbufferStorage", es_glRenderbufferStorage },
    { "OPENGL32.dll", "glRenderbufferStorageMultisample", es_glRenderbufferStorageMultisample },
    { "OPENGL32.dll", "glCopyTexSubImage2D", es_glCopyTexSubImage2D },
    { "OPENGL32.dll", "glCreateShader", es_glCreateShader },
    { "OPENGL32.dll", "glPolygonMode", es_glPolygonMode },
    { "OPENGL32.dll", "glPointSize", es_glPointSize },
    { "OPENGL32.dll", "glBindFragDataLocation", es_glBindFragDataLocation },
    { "OPENGL32.dll", "glClearDepth", es_glClearDepth },
    { "OPENGL32.dll", "glDepthRange", es_glDepthRange },
    { "OPENGL32.dll", "glDrawBuffer", es_glDrawBuffer },
    { "OPENGL32.dll", "glMapBuffer", es_glMapBuffer },
    { "OPENGL32.dll", "glEnable", es_glEnable },
    { "OPENGL32.dll", "glDisable", es_glDisable },
    { "OPENGL32.dll", "glTexImage2D", es_glTexImage2D },
    { "OPENGL32.dll", "glTexSubImage2D", es_glTexSubImage2D },
    { "OPENGL32.dll", "glTexImage3D", es_glTexImage3D },
    { "OPENGL32.dll", "glTexSubImage3D", es_glTexSubImage3D },
    { "OPENGL32.dll", "glTexParameteri", es_glTexParameteri },
    { "OPENGL32.dll", "glCompressedTexSubImage3D", es_glCompressedTexSubImage3D },
    { "OPENGL32.dll", "glCompressedTexSubImage2D", es_glCompressedTexSubImage2D },
    { "OPENGL32.dll", "glCompressedTexImage2D", es_glCompressedTexImage2D },
    { "OPENGL32.dll", "glCompressedTexImage3D", es_glCompressedTexImage3D },
    { "OPENGL32.dll", "glTexStorage3D", es_glTexStorage3D },
    { "OPENGL32.dll", "glTexStorage2D", es_glTexStorage2D },
    { "OPENGL32.dll", "glBlitFramebuffer", es_glBlitFramebuffer },
    { "OPENGL32.dll", "glBindBuffer", es_glBindBuffer },
    { "OPENGL32.dll", "glBindBufferARB", es_glBindBuffer },
    { "OPENGL32.dll", "glBufferData", es_glBufferData },
    { "OPENGL32.dll", "glBufferDataARB", es_glBufferData },
    { "OPENGL32.dll", "glBufferSubData", es_glBufferSubData },
    { "OPENGL32.dll", "glBufferSubDataARB", es_glBufferSubData },
    { "OPENGL32.dll", "glActiveTexture", es_glActiveTexture },
    { "OPENGL32.dll", "glActiveTextureARB", es_glActiveTexture },
    { "OPENGL32.dll", "glBindTexture", es_glBindTexture },
    { "OPENGL32.dll", "glDeleteTextures", es_glDeleteTextures },
    { "OPENGL32.dll", "glDeleteBuffers", es_glDeleteBuffers },
    { "OPENGL32.dll", "glTexBuffer", es_glTexBuffer },
    { "OPENGL32.dll", "glTexBufferARB", es_glTexBuffer },
    { "OPENGL32.dll", "glTexBufferEXT", es_glTexBuffer },
    { "OPENGL32.dll", "glTexBufferOES", es_glTexBuffer },
    { "OPENGL32.dll", "glTexBufferRange", es_glTexBufferRange },
    { "OPENGL32.dll", "glTexBufferRangeEXT", es_glTexBufferRange },
    { "OPENGL32.dll", "glTexBufferRangeOES", es_glTexBufferRange },
    { 0 }
};

/* registered before gl_bridge's import table so these win in w64_find */
__attribute__((constructor(101))) static void gl_es_init(void) { w64_register(es_exports); }
