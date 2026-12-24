/* What the log says when the game crashes: without this it simply ended there, and only Android had a report, which nobody but the
 * maker of a phone's logs sees. One "FATAL:" line (the menu shows it and "Export log" sends it) and the way to the place, then the
 * signal goes on to whoever handled it before, so Android's own report is still made.
 * "game" numbers are places in Mewgenics.exe, "main+" ones in this library (llvm-symbolizer). */
#define _GNU_SOURCE
#include "w64.h"
#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/syscall.h>
#include <ucontext.h>
#include <unistd.h>

uint64_t w64_jit_va_of_pc(uint64_t pc);
extern __thread uint8_t *w64_teb;
static const int k_sig[] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT };
enum { SIGS = sizeof k_sig / sizeof *k_sig };
static struct sigaction g_was[SIGS];
static int g_once;

/* the place as text; 0 if the number is none */
static int place(char *out, size_t cap, uint64_t v)
{
    Dl_info di;
    if (v < 0x10000 || v >> 48) return 0;
#ifdef W64_LAZY_JIT
    uint64_t va = w64_jit_va_of_pc(v);
    if (va) { snprintf(out, cap, "game %llx", (unsigned long long)va); return 1; }
#endif
    if (!dladdr((void *)(uintptr_t)v, &di) || !di.dli_fname) return 0;
    const char *b = strrchr(di.dli_fname, '/');
    b = b ? b + 1 : di.dli_fname;
    snprintf(out, cap, "%.24s+%llx %.40s", strcmp(b, "libmain.so") ? b : "main", (unsigned long long)(v - (uint64_t)(uintptr_t)di.dli_fbase), di.dli_sname ? di.dli_sname : "");
    return 1;
}
static void on_crash(int sig, siginfo_t *si, void *uc_)
{
    int e = errno, first = !__atomic_exchange_n(&g_once, 1, __ATOMIC_ACQ_REL);
    if (first) {
        alarm(5);                               /* a lock held by the code that crashed must not turn this into a hang */
        ucontext_t *uc = uc_;
        uint64_t pc = 0, lr = 0, sp = 0;
#if defined(__aarch64__)
        pc = (uint64_t)uc->uc_mcontext.pc; lr = (uint64_t)uc->uc_mcontext.regs[30]; sp = (uint64_t)uc->uc_mcontext.sp;
#elif defined(__x86_64__)
        pc = (uint64_t)uc->uc_mcontext.gregs[REG_RIP]; sp = (uint64_t)uc->uc_mcontext.gregs[REG_RSP];
#endif
        char at[90] = "?", th[20] = "";
        pthread_getname_np(pthread_self(), th, sizeof th);
        place(at, sizeof at, pc);
        w64_log("FATAL: signal %d (code %d) at address %p in %s, thread %s", sig, si->si_code, si->si_addr, at, th);
        if (lr && place(at, sizeof at, lr)) w64_log("  called from %s", at);
        /* everything on the stack that looks like code; old values are among it */
        for (int i = 0, n = 0; sp && i < 480 && n < 28; i++)
            if (place(at, sizeof at, ((const uint64_t *)(uintptr_t)sp)[i])) { w64_log("  <%d> %s", i, at); n++; }
        if (w64_teb) w64_backtrace(w64_cpu());
        fflush(stderr);
        alarm(0);
    }
    for (int i = 0; i < SIGS; i++) if (k_sig[i] == sig) sigaction(sig, &g_was[i], NULL);
    errno = e;
    /* a fault happens again as soon as this returns; a signal that was sent has to be sent again */
    if (si->si_code <= 0) syscall(SYS_tgkill, getpid(), (pid_t)syscall(SYS_gettid), sig);
}
void w64_crash_log(void)
{
    struct sigaction sa = { 0 };
    sa.sa_sigaction = on_crash;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigemptyset(&sa.sa_mask);
    for (int i = 0; i < SIGS; i++) sigaction(k_sig[i], &sa, &g_was[i]);
}
