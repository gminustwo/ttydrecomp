// (test) LARECOMP_SAMPLE=<from>:<to>: a sampling profile of the game's graphics thread - the game's rendering code and
// our command translation in it (runtime/nvn/vulkan/exec.c vk_pace_frame calls plat_sample_frame each presented
// frame) - between those frames. Every millisecond the thread is busy, where it is (and on Windows the calls that led
// there) is taken; at <to> the samples are written to build/samples.txt (LARECOMP_SAMPLE_OUT), one line each, where
// it was first and then its callers, separated by ';':
//   f_<guest address>      the game's code (runtime/dispatch.c rt_host_fn_name)
//   exe+0x<offset>         the program's own, from its start - tools/samples.py names them (llvm-symbolizer)
//                          and sums the samples by function, by caller and by group
//   <library>!<name>       a library's (the graphics driver, the C library, ...): the nearest name it exports before
// Windows: a thread suspends it every millisecond and reads it - the stack walked with the program's unwind data -
// counting only samples in which it ran since the last (QueryThreadCycleTime). Linux: a timer on the thread's own CPU
// time sends it SIGPROF every millisecond it runs (where it is only).
#ifdef __linux__
#define _GNU_SOURCE
#endif
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"
#include "rt.h"

const char *rt_host_fn_name(uint64_t pc, uint64_t *offset);  // runtime/dispatch.c

#define DEPTH 16
#define SAMPLE_MAX (1u << 17)  // (over 2 minutes of busy time)
static uint64_t (*g_st)[DEPTH];  // each sample: where it was, then the return addresses (0: no more)
static volatile uint32_t g_n;

static uint64_t exe_base(void);
static bool in_exe(uint64_t pc);
static void lib_name(uint64_t pc, char *out, size_t n);

// (names by address, worked out once each: a stack's frames repeat from sample to sample)
#define NAMES (1u << 16)
static struct { uint64_t pc; char name[88]; } *g_names;
static const char *name_of(uint64_t pc) {
    uint32_t h = (uint32_t)((pc * 0x9E3779B97F4A7C15ull) >> 48) & (NAMES - 1);
    for (uint32_t i = 0; i < NAMES; i++, h = (h + 1) & (NAMES - 1)) {
        if (g_names[h].pc == pc) return g_names[h].name;
        if (g_names[h].pc) continue;
        g_names[h].pc = pc;
        uint64_t off = 0;
        const char *s = rt_host_fn_name(pc, &off);
        if (s) snprintf(g_names[h].name, sizeof g_names[h].name, "%s", s);
        else if (in_exe(pc)) snprintf(g_names[h].name, sizeof g_names[h].name, "exe+0x%llx", (unsigned long long)(pc - exe_base()));
        else lib_name(pc, g_names[h].name, sizeof g_names[h].name);
        return g_names[h].name;
    }
    return "?";
}

// The samples written out (after the sampling stopped: nothing here runs in a signal handler)
static void report(long from, long to) {
    uint32_t n = g_n;
    g_names = calloc(NAMES, sizeof *g_names);
    const char *out = getenv("LARECOMP_SAMPLE_OUT") ? getenv("LARECOMP_SAMPLE_OUT") : "build/samples.txt";
    FILE *f = g_names ? fopen(out, "w") : NULL;
    if (f) fprintf(f, "# graphics thread, frames %ld-%ld, %u samples\n", from, to, n);
    for (uint32_t i = 0; f && i < n; i++) {
        for (int d = 0; d < DEPTH && g_st[i][d]; d++) fprintf(f, "%s%s", d ? ";" : "", name_of(g_st[i][d]));
        fputc('\n', f);
    }
    if (f) fclose(f);
    LOG("[sample] %u samples of the graphics thread (frames %ld-%ld): %s\n", n, from, to, out);
    free(g_names);
    g_names = NULL;
}

static bool parse(long *from, long *to) {
    const char *e = getenv("LARECOMP_SAMPLE");
    return e && sscanf(e, "%ld:%ld", from, to) == 2 && *from >= 0 && *to > *from;
}

#ifdef _WIN32
#include <windows.h>

static HANDLE g_thread;
static volatile LONG g_on;
static HANDLE g_sampler;

// The suspended thread's stack from its context: each frame's caller by the unwind data of the function it's in (a
// function without any - a leaf - returns to the address on top of the stack)
static int walk(CONTEXT *c, uint64_t *st) {
    int d = 0;
    st[d++] = c->Rip;
    while (d < DEPTH) {
        DWORD64 base = 0;
        PRUNTIME_FUNCTION fn = RtlLookupFunctionEntry(c->Rip, &base, NULL);
        if (fn) {
            void *data = NULL;
            DWORD64 frame = 0;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, c->Rip, fn, c, &data, &frame, NULL);
        } else if (d == 1) {
            c->Rip = *(DWORD64 *)(uintptr_t)c->Rsp;
            c->Rsp += 8;
        } else break;
        if (!c->Rip) break;
        st[d++] = c->Rip;
    }
    if (d < DEPTH) st[d] = 0;
    return d;
}

static DWORD WINAPI sampler(void *arg) {
    (void)arg;
    ULONG64 last = 0;
    QueryThreadCycleTime(g_thread, &last);
    while (g_on) {
        Sleep(1);
        if (SuspendThread(g_thread) == (DWORD)-1) continue;
        ULONG64 cyc = 0;
        QueryThreadCycleTime(g_thread, &cyc);
        CONTEXT c;
        memset(&c, 0, sizeof c);
        c.ContextFlags = CONTEXT_FULL;
        // (ran for at least a tenth of the interval since the last look - about 0.4 M cycles: busy, not waiting)
        if (cyc - last > 400000 && GetThreadContext(g_thread, &c) && g_n < SAMPLE_MAX) {
            walk(&c, g_st[g_n]);
            g_n++;
        }
        last = cyc;
        ResumeThread(g_thread);
    }
    return 0;
}

static uint64_t exe_base(void) { return (uint64_t)(uintptr_t)GetModuleHandleA(NULL); }
static bool in_exe(uint64_t pc) {
    HMODULE m;
    return GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                              (LPCSTR)(uintptr_t)pc, &m) && m == GetModuleHandleA(NULL);
}
// "<library>!<the nearest exported name before pc>" (or the library alone)
static void lib_name(uint64_t pc, char *out, size_t n) {
    uint64_t off = 0;
    const char *lib = plat_symbol(pc, &off);
    if (!lib) { snprintf(out, n, "?"); return; }
    const uint8_t *base = (const uint8_t *)(uintptr_t)(pc - off);
    const IMAGE_NT_HEADERS *nt = (const IMAGE_NT_HEADERS *)(base + ((const IMAGE_DOS_HEADER *)base)->e_lfanew);
    const IMAGE_DATA_DIRECTORY *dir = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    const char *best = NULL;
    uint32_t best_rva = 0;
    if (dir->VirtualAddress && dir->Size) {
        const IMAGE_EXPORT_DIRECTORY *ex = (const IMAGE_EXPORT_DIRECTORY *)(base + dir->VirtualAddress);
        const uint32_t *fns = (const uint32_t *)(base + ex->AddressOfFunctions);
        const uint32_t *names = (const uint32_t *)(base + ex->AddressOfNames);
        const uint16_t *ords = (const uint16_t *)(base + ex->AddressOfNameOrdinals);
        for (uint32_t i = 0; i < ex->NumberOfNames; i++) {
            uint32_t rva = fns[ords[i]];
            if (rva <= off && rva >= best_rva) best_rva = rva, best = (const char *)(base + names[i]);
        }
    }
    if (best) snprintf(out, n, "%s!%s", lib, best);
    else snprintf(out, n, "%s", lib);
}

void plat_sample_frame(uint64_t frame) {
    static int state = -1;  // -1 not read yet, 0 off, 1 waiting for <from>, 2 sampling
    static long from, to;
    if (state < 0) state = parse(&from, &to) ? 1 : 0;
    if (!state) return;
    if (state == 1 && (long)frame >= from) {
        g_st = malloc(SAMPLE_MAX * sizeof *g_st);
        if (!g_st || !DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &g_thread,
                                      THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, 0)) {
            state = 0;
            return;
        }
        g_on = 1;
        g_sampler = CreateThread(NULL, 0, sampler, NULL, 0, NULL);
        SetThreadPriority(g_sampler, THREAD_PRIORITY_TIME_CRITICAL);
        LOG("[sample] sampling the graphics thread from frame %llu\n", (unsigned long long)frame);
        state = 2;
    } else if (state == 2 && (long)frame >= to) {
        g_on = 0;
        WaitForSingleObject(g_sampler, INFINITE);
        CloseHandle(g_sampler);
        CloseHandle(g_thread);
        report(from, to);
        state = 0;
    }
}

#elif defined(__linux__)
#include <dlfcn.h>
#include <link.h>
#include <signal.h>
#include <sys/syscall.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>

#ifndef sigev_notify_thread_id
#define sigev_notify_thread_id _sigev_un._tid
#endif

static timer_t g_timer;

static void on_prof(int sig, siginfo_t *si, void *uc) {
    (void)sig, (void)si;
    uint32_t n = g_n;
    if (n < SAMPLE_MAX) {
#if defined(__x86_64__)
        g_st[n][0] = (uint64_t)((ucontext_t *)uc)->uc_mcontext.gregs[REG_RIP];
#elif defined(__aarch64__)
        g_st[n][0] = (uint64_t)((ucontext_t *)uc)->uc_mcontext.pc;
#endif
        g_st[n][1] = 0;
        g_n = n + 1;
    }
}

static uint64_t g_exe_lo, g_exe_hi, g_exe_load;
static int exe_range(struct dl_phdr_info *info, size_t size, void *data) {
    (void)size, (void)data;
    if (info->dlpi_name && info->dlpi_name[0]) return 0;  // (the first, unnamed one: the program)
    g_exe_load = info->dlpi_addr;
    for (int i = 0; i < info->dlpi_phnum; i++)
        if (info->dlpi_phdr[i].p_type == PT_LOAD) {
            uint64_t lo = info->dlpi_addr + info->dlpi_phdr[i].p_vaddr, hi = lo + info->dlpi_phdr[i].p_memsz;
            if (!g_exe_lo || lo < g_exe_lo) g_exe_lo = lo;
            if (hi > g_exe_hi) g_exe_hi = hi;
        }
    return 1;
}
static uint64_t exe_base(void) { return g_exe_load; }  // (position-independent: offsets are its own addresses)
static bool in_exe(uint64_t pc) {
    if (!g_exe_hi) dl_iterate_phdr(exe_range, NULL);
    return pc >= g_exe_lo && pc < g_exe_hi;
}
static void lib_name(uint64_t pc, char *out, size_t n) {
    Dl_info di;
    if (!dladdr((void *)(uintptr_t)pc, &di) || !di.dli_fname) { snprintf(out, n, "?"); return; }
    const char *b = strrchr(di.dli_fname, '/');
    snprintf(out, n, "%s%s%s", b ? b + 1 : di.dli_fname, di.dli_sname ? "!" : "", di.dli_sname ? di.dli_sname : "");
}

void plat_sample_frame(uint64_t frame) {
    static int state = -1;
    static long from, to;
    if (state < 0) state = parse(&from, &to) ? 1 : 0;
    if (!state) return;
    if (state == 1 && (long)frame >= from) {
        g_st = malloc(SAMPLE_MAX * sizeof *g_st);
        struct sigaction sa;
        memset(&sa, 0, sizeof sa);
        sa.sa_sigaction = on_prof;
        sa.sa_flags = SA_SIGINFO | SA_RESTART;
        sigemptyset(&sa.sa_mask);
        struct sigevent ev;
        memset(&ev, 0, sizeof ev);
        ev.sigev_notify = SIGEV_THREAD_ID;
        ev.sigev_signo = SIGPROF;
        ev.sigev_notify_thread_id = (pid_t)syscall(SYS_gettid);
        struct itimerspec its = {{0, 1000000}, {0, 1000000}};
        // (this thread's CPU time: it ticks only while the thread runs, so waits aren't sampled or interrupted)
        if (!g_st || sigaction(SIGPROF, &sa, NULL) || timer_create(CLOCK_THREAD_CPUTIME_ID, &ev, &g_timer) ||
            timer_settime(g_timer, 0, &its, NULL)) {
            state = 0;
            return;
        }
        LOG("[sample] sampling the graphics thread from frame %llu\n", (unsigned long long)frame);
        state = 2;
    } else if (state == 2 && (long)frame >= to) {
        timer_delete(g_timer);
        signal(SIGPROF, SIG_IGN);
        report(from, to);
        state = 0;
    }
}

#else
void plat_sample_frame(uint64_t frame) {
    (void)frame;
    (void)report;
    (void)parse;
}
static uint64_t exe_base(void) { return 0; }
static bool in_exe(uint64_t pc) { (void)pc; return false; }
static void lib_name(uint64_t pc, char *out, size_t n) { (void)pc; snprintf(out, n, "?"); }
#endif
