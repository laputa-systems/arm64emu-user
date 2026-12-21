/* SPDX-License-Identifier: Apache-2.0 */
/* Persistent translation cache (experiment, x86-64 hosts, A64_PCACHE=<dir>).
 *
 * A translated block is a pure function of (guest pc, the guest words it was
 * decoded from, the thread's FP-mode set, the host capabilities and codegen
 * knobs, this build of the emulator) plus its position in the code cache. The
 * cache stores the emitted bytes with their relocation sites and replays them
 * after proving every input but the build and host (which key the file) equal
 * to the live ones. See docs/jit.md. */
#ifndef A64_PCACHE_H
#define A64_PCACHE_H

#include "jit_priv.h"

#if defined(__x86_64__)

#define PCACHE_FIX_MAX 1024
#define PCACHE_ENT_MAX (JIT_BLOCK_MAX_BYTES + 4 * JIT_RELOC_MAX + 8 * PCACHE_FIX_MAX + \
                        4 * JIT_MAX_BLOCK_INSNS + 256)

/* A validated entry, copied out of the (untrusted) file. */
typedef struct {
    const u32 *reloc, *fix;
    const u8 *code;
    u64 exit_pc[2];
    u32 ninsns, code_len, nreloc, nfix, exit_off[2];
    u64 buf[PCACHE_ENT_MAX / 8];
} PCHit;

int  pcache_active(void);
int  pcache_verify(void);
/* The program image just loaded, named by guest path, size and mtime (a rebuild
 * starts a new partition; a same-size, same-mtime rewrite keeps it, and any
 * block whose words changed simply stops matching). `rootfs` is the host
 * prefix of the guest's root, empty for "/": a cache directory the guest can
 * reach through it or a writable bind is refused. */
void pcache_image(const char *rootfs, const char *path, int fd, u64 exe_lo, u64 exe_hi,
                  u64 interp_lo, u64 interp_hi);
/* Per-thread buffer for a validated entry, NULL if it cannot be allocated. */
PCHit *pcache_hit_buf(void);
void pcache_hit_free(void);
/* 1: *hit holds the block; 0: miss; -1: the entry fetch faulted (recorded). */
int  pcache_lookup(CPU *c, u64 pc, u8 fpmode, PCHit *hit);
void pcache_materialize(const PCHit *h, u8 *rw, const u8 *rx,
                        const u8 *epilogue_rx, u32 block_index);
/* Does the cached entry equal what the emitter just produced at b? */
int  pcache_same(const PCHit *h, const JitEnv *env, const JBlock *b,
                 u32 fixups_before, u32 code_len);
void pcache_record(const JitEnv *env, const JBlock *b, u8 fpmode,
                   const u32 *words, u32 code_len, u32 fixups_before);
void pcache_time_install(u64 ns);
void pcache_flush(void);
void pcache_exec(void);
void pcache_fork_child(void);

#else

typedef struct {
    const u32 *reloc, *fix;
    const u8 *code;
    u64 exit_pc[2];
    u32 ninsns, code_len, nreloc, nfix, exit_off[2];
} PCHit;
static inline int  pcache_active(void) { return 0; }
static inline int  pcache_verify(void) { return 0; }
static inline void pcache_image(const char *rootfs, const char *path, int fd, u64 a, u64 b,
                                u64 c, u64 d) {
    (void)rootfs; (void)path; (void)fd; (void)a; (void)b; (void)c; (void)d;
}
static inline PCHit *pcache_hit_buf(void) { return NULL; }
static inline void pcache_hit_free(void) {}
static inline int  pcache_lookup(CPU *c, u64 pc, u8 fpmode, PCHit *hit) {
    (void)c; (void)pc; (void)fpmode; (void)hit;
    return 0;
}
static inline void pcache_materialize(const PCHit *h, u8 *rw, const u8 *rx,
                                      const u8 *epi, u32 idx) {
    (void)h; (void)rw; (void)rx; (void)epi; (void)idx;
}
static inline int  pcache_same(const PCHit *h, const JitEnv *env, const JBlock *b,
                               u32 fb, u32 len) {
    (void)h; (void)env; (void)b; (void)fb; (void)len;
    return 1;
}
static inline void pcache_record(const JitEnv *env, const JBlock *b, u8 fpmode,
                                 const u32 *words, u32 len, u32 fb) {
    (void)env; (void)b; (void)fpmode; (void)words; (void)len; (void)fb;
}
static inline void pcache_time_install(u64 ns) { (void)ns; }
static inline void pcache_flush(void) {}
static inline void pcache_exec(void) {}
static inline void pcache_fork_child(void) {}

#endif
#endif
