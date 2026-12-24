/*
 * android_main.c - SDL3 entry on Android. SDLActivity calls SDL_main on its SDLThread with
 * the arguments MewActivity.getArguments() returns: <game dir> <user dir>.
 *
 * Debug switches come from the system property debug.mew.env ("W64_TRACE=1;W64_GLCHECK=1").
 */
#define _GNU_SOURCE
#include "w64.h"
#include <SDL3/SDL.h>
#include <android/log.h>
#include <dirent.h>
#include <fcntl.h>
#include <jni.h>
#include <pthread.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/system_properties.h>
#include <unistd.h>

extern int w64_gles, w64_glcheck;
void w64_set_mouse_mode(int mode);
int  w64_get_mouse_mode(void);
void w64_set_middle_hold(int on);
int  w64_get_middle_hold(void);

JNIEXPORT void JNICALL Java_ch_plum_mewgenics_MewActivity_nativeSetMouseMode(JNIEnv *e, jclass c, jint m) { (void)e; (void)c; w64_set_mouse_mode((int)m); }
int  w64_game_visible(void);

JNIEXPORT jboolean JNICALL Java_ch_plum_mewgenics_MewActivity_nativeGameVisible(JNIEnv *e, jclass c)      { (void)e; (void)c; return w64_game_visible() ? JNI_TRUE : JNI_FALSE; }
JNIEXPORT jint JNICALL Java_ch_plum_mewgenics_MewActivity_nativeGetMouseMode(JNIEnv *e, jclass c)         { (void)e; (void)c; return (jint)w64_get_mouse_mode(); }
JNIEXPORT void JNICALL Java_ch_plum_mewgenics_MewActivity_nativeSetMiddleHold(JNIEnv *e, jclass c, jboolean on) { (void)e; (void)c; w64_set_middle_hold(on ? 1 : 0); }
JNIEXPORT jboolean JNICALL Java_ch_plum_mewgenics_MewActivity_nativeGetMiddleHold(JNIEnv *e, jclass c)    { (void)e; (void)c; return w64_get_middle_hold() ? JNI_TRUE : JNI_FALSE; }

void w64_shutdown(int code)
{
    w64_log("[android] exit %d", code);
    _exit(code);
}

static void env_from_property(void)
{
    char v[PROP_VALUE_MAX] = "";
    __system_property_get("debug.mew.env", v);
    if (!v[0]) return;
    char *save = NULL;
    for (char *t = strtok_r(v, ";", &save); t; t = strtok_r(NULL, ";", &save)) {
        char *eq = strchr(t, '=');
        if (!eq) continue;
        *eq = 0;
        setenv(t, eq + 1, 1);
        __android_log_print(ANDROID_LOG_INFO, "mew", "env %s=%s", t, eq + 1);
    }
}

/* Mods (from MewDroid Duo): every folder in <game>/mods goes to the game with -modpaths, as the PC launcher does. Names that
 * start with "_" (switched off) or contain a space (the arguments are split at spaces) are skipped. */
static int by_name(const struct dirent **a, const struct dirent **b) { return strcasecmp((*a)->d_name, (*b)->d_name); }
static void mods_args(void)
{
    char dir[1100], arg[4096] = "";
    snprintf(dir, sizeof dir, "%s/mods", w64_gamedir);
    struct dirent **all;
    int count = scandir(dir, &all, NULL, by_name), n = 0;
    for (int i = 0; i < count; i++) {
        const struct dirent *e = all[i];
        char full[1400];
        struct stat st;
        if (e->d_name[0] == '.' || e->d_name[0] == '_') continue;
        snprintf(full, sizeof full, "%s/%s", dir, e->d_name);
        if (stat(full, &st) || !S_ISDIR(st.st_mode)) continue;
        size_t l = strlen(arg);
        if (strchr(e->d_name, ' ') || l + strlen(e->d_name) + 32 > sizeof arg) { __android_log_print(ANDROID_LOG_WARN, "mew", "mod skipped: %s", e->d_name); continue; }
        snprintf(arg + l, sizeof arg - l, "%sC:\\Game\\mods\\%s", n++ ? " " : "-modpaths ", e->d_name);
    }
    for (int i = 0; i < count; i++) free(all[i]);
    if (count >= 0) free(all);
    if (n) setenv("W64_ARGS", arg, 1);
}

static char g_exe[1100];
static int g_rc;
static void *game_thread(void *arg)
{
    (void)arg;
    if (w64_load(g_exe)) { w64_log("[android] cannot load %s", g_exe); g_rc = 2; return NULL; }
    g_rc = w64_run_entry();
    return NULL;
}

/* "/sdcard/Android/data/<app id>/files/<sub>" for a start without arguments; the app id is the
 * process name without the ":game" suffix. */
static void default_dir(char *out, size_t cap, const char *sub)
{
    char id[256] = "";
    FILE *f = fopen("/proc/self/cmdline", "r");
    if (f) { if (!fgets(id, sizeof id, f)) id[0] = 0; fclose(f); }
    id[strcspn(id, ":")] = 0;
    snprintf(out, cap, "/sdcard/Android/data/%s/files/%s", id, sub);
}

__attribute__((visibility("default"))) int SDL_main(int argc, char *argv[])
{
    env_from_property();
    if (argc > 1) snprintf(w64_gamedir, sizeof w64_gamedir, "%s", argv[1]);
    else default_dir(w64_gamedir, sizeof w64_gamedir, "game");
    if (argc > 2) snprintf(w64_userdir, sizeof w64_userdir, "%s", argv[2]);
    else default_dir(w64_userdir, sizeof w64_userdir, "user");
    mkdir(w64_userdir, 0777);
    mods_args();
    char logp[1200];
    snprintf(logp, sizeof logp, "%s/runtime.log", w64_userdir);
    /* the logs of the five starts before this one stay: runtime-1.log is the last one, runtime-5.log the oldest */
    for (int i = 5; i >= 1; i--) {
        char from[1200], to[1200];
        if (i == 1) snprintf(from, sizeof from, "%s", logp);
        else snprintf(from, sizeof from, "%s/runtime-%d.log", w64_userdir, i - 1);
        snprintf(to, sizeof to, "%s/runtime-%d.log", w64_userdir, i);
        rename(from, to);
    }
    unlink(logp);
    setenv("W64_LOGFILE", logp, 0);
    if (getenv("W64_TRACE")) w64_trace = atoi(getenv("W64_TRACE"));
    if (getenv("W64_GLCHECK")) w64_glcheck = 1;
    w64_gles = 1;
    if (getenv("W64_ARGS")) w64_log("[mods] %s", getenv("W64_ARGS"));
    if (chdir(w64_gamedir)) {}
    snprintf(g_exe, sizeof g_exe, "%s/Mewgenics.exe", w64_gamedir);
    w64_log("[android] game %s user %s", w64_gamedir, w64_userdir);
    w64_crash_log();
    SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
    /* the lifted code keeps every guest call as a host frame: big stack */
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, 256u << 20);
    pthread_t th;
    if (pthread_create(&th, &at, game_thread, NULL)) { w64_log("[android] pthread_create failed"); return 1; }
    pthread_join(th, NULL);
    w64_log("[android] game returned %d", g_rc);
    w64_shutdown(g_rc);
    return g_rc;
}

#ifdef W64_LAZY_JIT
/* ---- Translate the game from the menu (Prepare.java) ---- */
#include <sys/mman.h>
extern int mew_pretranslate(const uint8_t *exe, size_t len, const char *cache_dir, int threads,
                            int32_t (*progress)(void *, int32_t, int32_t), void *ctx);
static volatile int32_t g_tr_done, g_tr_total;
static int32_t tr_progress(void *ctx, int32_t done, int32_t total)
{
    (void)ctx;
    g_tr_total = total;
    if (done > g_tr_done) g_tr_done = done;
    return 1;
}
/* functions translated, or < 0 (see w64_jit_pretranslate; -3: the file cannot be read) */
JNIEXPORT jint JNICALL Java_ch_plum_mewgenics_Prepare_nativeTranslate(JNIEnv *e, jclass c, jstring exe, jstring dir, jint threads)
{
    (void)c;
    const char *path = (*e)->GetStringUTFChars(e, exe, NULL), *cd = (*e)->GetStringUTFChars(e, dir, NULL);
    int r = -3, fd = open(path, O_RDONLY | O_CLOEXEC);
    off_t len = fd >= 0 ? lseek(fd, 0, SEEK_END) : -1;
    g_tr_done = g_tr_total = 0;
    if (len > 0) {
        void *m = mmap(NULL, (size_t)len, PROT_READ, MAP_PRIVATE, fd, 0);
        if (m != MAP_FAILED) {
            r = mew_pretranslate(m, (size_t)len, cd, threads, tr_progress, NULL);
            munmap(m, (size_t)len);
        }
    }
    if (fd >= 0) close(fd);
    (*e)->ReleaseStringUTFChars(e, exe, path);
    (*e)->ReleaseStringUTFChars(e, dir, cd);
    return r;
}
JNIEXPORT jlong JNICALL Java_ch_plum_mewgenics_Prepare_nativeProgress(JNIEnv *e, jclass c)
{
    (void)e; (void)c;
    return ((jlong)g_tr_done << 32) | (uint32_t)g_tr_total;
}
#endif
