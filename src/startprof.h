/* SPDX-License-Identifier: Apache-2.0 */
#ifndef A64_STARTPROF_H
#define A64_STARTPROF_H
#include <time.h>
#include "types.h"

/* A64_PROFILE=1 prints one line per process image to stderr when the image
 * ends (exit or execve); A64_PROFILE=<path> appends the line to <path>. */
extern int g_sprof;

static inline u64 sprof_now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (u64)t.tv_sec * 1000000000u + (u64)t.tv_nsec;
}

void sprof_init(void);
void sprof_phase(const char *name);
void sprof_exec_enter(void);
void sprof_exec_boundary(void);
void sprof_image_ready(const char *name);
void sprof_report(const char *why);
void sprof_fork_child(void);
void sprof_add_jit(u64 ns);
void sprof_add_syscall(u64 ns, u32 gen);
u32 sprof_gen(void);
void sprof_pd_fill(void);
#endif
