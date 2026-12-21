/* SPDX-License-Identifier: Apache-2.0 */
/* Startup and per-image cost breakdown (A64_PROFILE). An image runs from the
 * emulator's main(), or from an execve's point of no return, to its exit or
 * next execve. Its line splits wall time into:
 *   load_ms     until the image's first instruction can run (argument
 *               parsing, host setup and the ELF load for the first image;
 *               the ELF load alone after an execve)
 *   jit_ms      translating blocks (-j), with jit_blocks translated
 *   syscall_ms  inside syscall dispatch, blocking waits included, with
 *               syscalls dispatched
 *   rest_ms     the remainder: guest code, dispatch and the interpreter
 * phases= gives the times since the image's start at which loading reached
 * each step: options parsed, host setup done, the execve path resolved and
 * the ELF loaded. A line also carries the process's CPU time and minor faults over the same span (all
 * threads; a fork child starts its own span at the fork) and pd_fills, the
 * interpreter's predecode cache fills. A process killed by a signal writes no
 * line. */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <unistd.h>

#include "startprof.h"

int g_sprof;
static const char *g_path;
static u64 g_t0, g_load_ns;
static struct rusage g_ru0;
static u64 g_jit_ns, g_jit_blocks, g_sys_ns, g_sys_n, g_pd;
static u32 g_gen;
static int g_ready;
static char g_name[256];
static u64 g_t_enter;
static struct { const char *name; u64 ns; } g_ph[8];
static int g_nph;

void sprof_init(void) {
    const char *s = getenv("A64_PROFILE");
    if (!s || !*s) return;
    g_sprof = 1;
    g_path = strcmp(s, "1") == 0 ? NULL : s;
    g_t0 = sprof_now();
    getrusage(RUSAGE_SELF, &g_ru0);
}

static void reset(u64 t0) {
    g_t0 = t0;
    g_nph = 0;
    getrusage(RUSAGE_SELF, &g_ru0);
    g_load_ns = 0;
    __atomic_store_n(&g_jit_ns, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&g_jit_blocks, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&g_sys_ns, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&g_sys_n, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&g_pd, 0, __ATOMIC_RELAXED);
    __atomic_add_fetch(&g_gen, 1, __ATOMIC_RELAXED);
}

static double ms(u64 ns) { return (double)ns / 1e6; }
static double tv_ms(struct timeval a, struct timeval b) {
    return (double)(b.tv_sec - a.tv_sec) * 1e3 + (double)(b.tv_usec - a.tv_usec) / 1e3;
}

static void phase_at(const char *name, u64 t) {
    if (g_nph >= (int)(sizeof g_ph / sizeof g_ph[0])) return;
    g_ph[g_nph].name = name;
    g_ph[g_nph].ns = t - g_t0;
    g_nph++;
}

void sprof_phase(const char *name) {
    if (g_sprof) phase_at(name, sprof_now());
}

static void report_at(const char *why, u64 end) {
    u64 wall = end - g_t0;
    struct rusage ru;
    getrusage(RUSAGE_SELF, &ru);
    u64 jit = __atomic_load_n(&g_jit_ns, __ATOMIC_RELAXED);
    u64 sys = __atomic_load_n(&g_sys_ns, __ATOMIC_RELAXED);
    s64 rest = (s64)wall - (s64)g_load_ns - (s64)jit - (s64)sys;
    char line[768];
    int n = snprintf(line, sizeof line,
        "[a64prof] pid=%d why=%s image=%s wall_ms=%.3f cpu_user_ms=%.3f cpu_sys_ms=%.3f"
        " minflt=%ld load_ms=%.3f jit_ms=%.3f jit_blocks=%llu syscall_ms=%.3f"
        " syscalls=%llu rest_ms=%.3f pd_fills=%llu phases=",
        (int)getpid(), why, g_name, ms(wall), tv_ms(g_ru0.ru_utime, ru.ru_utime),
        tv_ms(g_ru0.ru_stime, ru.ru_stime), ru.ru_minflt - g_ru0.ru_minflt,
        ms(g_load_ns), ms(jit),
        (unsigned long long)__atomic_load_n(&g_jit_blocks, __ATOMIC_RELAXED), ms(sys),
        (unsigned long long)__atomic_load_n(&g_sys_n, __ATOMIC_RELAXED),
        (double)rest / 1e6, (unsigned long long)__atomic_load_n(&g_pd, __ATOMIC_RELAXED));
    if (n <= 0 || (size_t)n >= sizeof line) return;
    for (int i = 0; i < g_nph && (size_t)n < sizeof line; i++)
        n += snprintf(line + n, sizeof line - (size_t)n, "%s%s:%.3f", i ? "," : "",
                      g_ph[i].name, ms(g_ph[i].ns));
    if ((size_t)n >= sizeof line - 1) n = (int)sizeof line - 2;
    line[n++] = '\n';
    int fd = g_path ? open(g_path, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0644) : 2;
    if (fd < 0) return;
    ssize_t w = write(fd, line, (size_t)n);
    (void)w;
    if (g_path) close(fd);
}

void sprof_report(const char *why) {
    if (g_sprof && g_ready) report_at(why, sprof_now());
}

void sprof_exec_enter(void) {
    if (g_sprof) g_t_enter = sprof_now();
}

void sprof_exec_boundary(void) {
    if (!g_sprof) return;
    u64 now = sprof_now();
    if (g_ready) {
        report_at("execve", g_t_enter);
        reset(g_t_enter);
    }
    g_ready = 0;
    phase_at("exec_resolve", now);
}

void sprof_image_ready(const char *name) {
    if (!g_sprof) return;
    snprintf(g_name, sizeof g_name, "%s", name);
    sprof_phase("elf_load");
    g_load_ns = sprof_now() - g_t0;
    g_ready = 1;
}

void sprof_fork_child(void) {
    if (!g_sprof) return;
    reset(sprof_now());
}

void sprof_add_jit(u64 ns) {
    __atomic_add_fetch(&g_jit_ns, ns, __ATOMIC_RELAXED);
    __atomic_add_fetch(&g_jit_blocks, 1, __ATOMIC_RELAXED);
}

u32 sprof_gen(void) { return __atomic_load_n(&g_gen, __ATOMIC_RELAXED); }

void sprof_add_syscall(u64 ns, u32 gen) {
    if (gen != sprof_gen()) return;
    __atomic_add_fetch(&g_sys_ns, ns, __ATOMIC_RELAXED);
    __atomic_add_fetch(&g_sys_n, 1, __ATOMIC_RELAXED);
}

void sprof_pd_fill(void) { __atomic_add_fetch(&g_pd, 1, __ATOMIC_RELAXED); }
