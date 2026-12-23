/* Windows ignores case in file names, most Linux file systems do not. */
#define _GNU_SOURCE
#include <dirent.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

/* Folders whose file system ignores case by itself (Android's /sdcard): there, a name that is not found does not exist,
 * and reading the whole folder to make sure is wasted. SQLite asks for a -journal and a -wal that are normally missing
 * each time the game reads its save, and through Android's storage service that took 3 ms each time. */
enum { NFOLD = 64 };
static char g_fold[NFOLD][512];
static int g_nfold;
static pthread_mutex_t g_fold_mu = PTHREAD_MUTEX_INITIALIZER;

static int fold_known(const char *dir)
{
    int r = 0;
    pthread_mutex_lock(&g_fold_mu);
    for (int i = 0; i < g_nfold && !r; i++) r = !strcmp(g_fold[i], dir);
    pthread_mutex_unlock(&g_fold_mu);
    return r;
}
static void fold_learn(const char *dir)
{
    if (strlen(dir) >= sizeof g_fold[0] || fold_known(dir)) return;
    pthread_mutex_lock(&g_fold_mu);
    if (g_nfold < NFOLD) strcpy(g_fold[g_nfold++], dir);
    pthread_mutex_unlock(&g_fold_mu);
}
/* does `name`, which is in `dir` (ends in /), answer to the same name in the other case too? */
static int folds(const char *dir, const char *name)
{
    char other[512], a[2048], b[2048];
    size_t n = strlen(name), flipped = 0;
    if (n >= sizeof other) return 0;
    for (size_t i = 0; i <= n; i++) {
        char c = name[i];
        int letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        other[i] = letter ? (char)(c ^ 32) : c;
        flipped += (size_t)letter;
    }
    struct stat sa, sb;
    if (!flipped || snprintf(a, sizeof a, "%s%s", dir, name) >= (int)sizeof a || snprintf(b, sizeof b, "%s%s", dir, other) >= (int)sizeof b) return 0;
    return !lstat(a, &sa) && !lstat(b, &sb) && sa.st_ino == sb.st_ino && sa.st_dev == sb.st_dev;
}

/* resolve each component case-insensitively when the exact path does not exist */
void w64_ci_resolve(char *p)
{
    struct stat st;
    if (!*p || lstat(p, &st) == 0) return;
    const char *last = strrchr(p, '/');
    if (last && (size_t)(last - p) + 1 < 512) {
        char dir[512];
        memcpy(dir, p, (size_t)(last - p) + 1); dir[last - p + 1] = 0;
        if (fold_known(dir)) return;
    }
    char out[2048];
    size_t on = 0;
    const char *s = p;
    if (*s == '/') { out[on++] = '/'; s++; }
    out[on] = 0;
    while (*s) {
        const char *e = strchr(s, '/');
        size_t n = e ? (size_t)(e - s) : strlen(s);
        char comp[512];
        if (n >= sizeof comp) return;
        memcpy(comp, s, n); comp[n] = 0;
        char trial[2048];
        snprintf(trial, sizeof trial, "%s%s", out, comp);
        if (lstat(trial, &st) != 0) {
            DIR *d = opendir(on ? out : ".");
            int found = 0, tried = 0;
            if (d) {
                struct dirent *de;
                while ((de = readdir(d))) {
                    if (!strcasecmp(de->d_name, comp)) { snprintf(comp, sizeof comp, "%s", de->d_name); found = 1; break; }
                    if (tried < 3 && strcmp(de->d_name, ".") && strcmp(de->d_name, "..") && ++tried && folds(out, de->d_name)) { fold_learn(out); break; }
                }
                closedir(d);
            }
            if (!found) return;     /* leave the original; caller gets ENOENT */
        }
        on += (size_t)snprintf(out + on, sizeof out - on, "%s%s", comp, e ? "/" : "");
        if (!e) break;
        s = e + 1;
    }
    snprintf(p, 1024, "%s", out);
}
