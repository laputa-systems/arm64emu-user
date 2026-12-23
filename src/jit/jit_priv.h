/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright 2026 Sylirre */
/* JIT internals shared between the runtime (jit.c) and the host backends.
 * One backend compiles per host (self-selected by #ifdef in backend_*.c);
 * jit.c provides inert stubs on hosts without one, so the runtime links
 * everywhere. */
#ifndef A64_JIT_PRIV_H
#define A64_JIT_PRIV_H

#include <stddef.h>
#include "cpu.h"
#include "mmu.h"     /* LIKELY/UNLIKELY, guest page constants */
#include "jit.h"

/* Basic-block budget: capped length, and a translation never crosses a 4 KB
 * guest page boundary (invalidation is page-granular). JIT_INSN_MAX_BYTES is
 * the worst-case emitted host bytes per guest instruction across backends;
 * translate() reserves the full budget up front so emission cannot overrun.
 * Reserving too little does not truncate a block: emission latches
 * overflow and translate() retries with half the instructions, and a single
 * instruction that cannot fit disables the JIT outright. */
#define JIT_MAX_BLOCK_INSNS 128
#define JIT_INSN_MAX_BYTES  64
#define JIT_BLOCK_MAX_BYTES (JIT_MAX_BLOCK_INSNS * JIT_INSN_MAX_BYTES + 256)

/* Per-thread code cache, in MiB: the default, and the largest A64_JIT_MB may
 * ask for. The default holds the working set of a large Rust test runner
 * (about 120k blocks, 80 MiB); a smaller cache flushed it again and again. */
#define JIT_CACHE_DEFAULT_MB 128
#define JIT_CACHE_MAX_MB 128

#define JIT_HASH_BITS 16                      /* block table buckets/thread */
#define JIT_HASH_SIZE (1u << JIT_HASH_BITS)
#define JIT_PAGE_BITS 12                      /* page->blocks index buckets */
#define JIT_PAGE_TBL  (1u << JIT_PAGE_BITS)
#define JIT_MAX_BLOCKS 262144                 /* arena cap; full -> flush */
#define JIT_MAX_FIXUPS (2 * JIT_MAX_BLOCKS)   /* bus-fault fixups; full -> stop
                                               * recording (those faults stay
                                               * fatal, nothing else changes) */

/* One inline memory access: the host code range of its fast path, and the
 * entry of the slow path the D-TLB probe would have branched to, both as
 * offsets from cache_rx. A host SIGBUS inside the fast range (a file truncated
 * from outside the address space, mem.c) is repaired by resuming at `slow`:
 * that path spills the block's cached guest registers and re-runs the access
 * through the helper, which is the only way out of generated code that does
 * not lose registers living nowhere else. Appended in increasing `fast` order
 * because blocks are bump-allocated, so a lookup is a binary search. */
typedef struct { u32 fast, slow; } JFixup;

#ifdef A64_TIERPROF
/* Research build (-DA64_TIERPROF, docs/roadmap.md "Forge as a second tier"):
 * per-block counters of entries and of the two chainable exits, written to
 * A64_TIERPROF=<dir> when the translations are dropped. */
enum { TIER_EXEC, TIER_EXIT0, TIER_EXIT1, TIER_BYTES, TIER_CTRS };
#endif

/* Exit identifiers returned by a block run: (block index << 1) | slot for a
 * chainable exit that just went back to the dispatcher, EXIT_NONE otherwise.
 * jit_run patches the exit site to jump straight to the successor block. */
#define JIT_EXIT_NONE 0xffffffffu

typedef struct JBlock {
    u64 pc;                     /* guest entry address (exact-match key) */
    u32 ninsns;                 /* guest instructions covered */
    u32 in_head;                /* incoming chained-edge list (edge pool), ~0 end */
    const u8 *code;             /* entry point in the RX view */
    struct JBlock *hash_next;   /* pc-hash chain */
    struct JBlock *page_next;   /* per-guest-page chain (invalidation) */
    u64 exit_pc[2];             /* chainable successor pcs (~0 = none) */
    u32 exit_off[2];            /* patch-site offset from code, in bytes */
    u32 stub_word0[2];          /* original first word at the patch site
                                 * (unpatch restores it; arm64 backend) */
    u8  patched[2];
} JBlock;

/* Incoming chain edges (for unpatching when a block is invalidated). */
typedef struct JEdge {
    u32 from;                   /* block index */
    u8  slot;
    u32 next;                   /* ~0 end */
} JEdge;

/* A thread's translation tables: one mapping, faulted in as it fills. A flush
 * hands the pages of hash back rather than clearing them. */
typedef struct JitTables {
    JBlock *hash[JIT_HASH_SIZE];
    JBlock *pages[JIT_PAGE_TBL];            /* chained via page_next */
    JBlock arena[JIT_MAX_BLOCKS];
    JEdge  edges[2 * JIT_MAX_BLOCKS];       /* incoming-chain edge pool */
    JFixup fixups[JIT_MAX_FIXUPS];          /* inline-memory-access faults */
} JitTables;

/* Per-thread JIT state. Generated code pins a host register on this struct
 * (x86-64: r15, arm64: x27) and addresses the fields BEFORE jcache at fixed
 * small offsets (arm64 LDR imm12 reach); keep new generated-code-visible
 * fields in that leading group, 8-aligned. */
/* Relocation sites of the block being emitted, collected for the persistent
 * translation cache (pcache.c) while `on` is set: each is (byte offset from the
 * block's code << 2) | JREL_*. `ovf` means the block outgrew the table and
 * cannot be cached. Heap-allocated only when the cache is active. */
#define JIT_RELOC_MAX 2048
typedef struct JReloc {
    u32 on, n, ovf;
    u32 v[JIT_RELOC_MAX];
} JReloc;

typedef struct JitEnv {
    CPU *c;                     /* pinned second register loads this (offset 0) */
    volatile u32 interrupt;     /* safepoint flag: signal/invalidate/mapping */
    u32 active;
    void *helper_exec1;         /* u32 (*)(CPU*, u64 pc, u32 insn) */
    void *helper_exec1_ic;      /* same, for IC IVAU (invalidates after) */
    void *dtlb;                 /* this thread's D-TLB base (jit_dtlb_base) */
    void *helper_ld;            /* u32 (*)(CPU*, u64 va, u64 pc, u32 desc) */
    void *helper_st;            /* u32 (*)(CPU*, u64 va, u64 val, u64 pc, u32) */
    void *helper_ldv;           /* u32 (*)(CPU*, u64 va, u64 pc, u32 desc) */
    void *helper_stv;           /* u32 (*)(CPU*, u64 va, u64 pc, u32 desc) */
    u64 tmp_spill[4];           /* spill homes for IR temps 0-2 (generated
                                 * code); slot 3 saves a fused memory run's
                                 * base VA across its bail-path helper calls.
                                 * NOTE: the backends index this by
                                 * (vreg - VREG_TMP0), and VREG_ZERO is
                                 * VREG_TMP0+3 — so a spill of VREG_ZERO
                                 * would land on the fused-run VA. It never
                                 * happens because VREG_ZERO is never marked
                                 * dirty; keep it that way. */
    u64 vconst[2];              /* 128-bit constant staging slot: generated
                                 * code stores a translate-time constant here
                                 * and movdqu-loads it (x86 pshufb LUTs and
                                 * byte-shift masks; no RIP-relative pools) */
#ifdef A64_TIERPROF
    u64 *tprof;                 /* research build only: TIER_CTRS counters per block */
    u32 **tier_words;           /* the guest words of each block */
#endif
    u32 slowmem;                /* A64_JIT_SLOWMEM: every mem op takes the
                                 * helper path (fast-path codegen bisection) */
    /* Sticky union of the FP modes (FPMODE_*) this thread's guest has asked
     * for; what it costs the inline FP surface is ir.h's vop_fpcr_blocked.
     * Sticky rather than tracking the live bits because clearing them back
     * would have to discard the cache again, and a guest that toggles the
     * mode would then flush on every toggle; one that sets flush-to-zero at
     * startup and leaves it -- which is what -ffast-math startup code does --
     * pays a single flush. */
    u8 fpmode_seen;

    /* Indirect-branch target cache, probed inline by generated code for
     * BR/BLR/RET: guest pc -> block entry. Purged on any invalidation. */
#define JIT_JC_BITS 12
#define JIT_JC_SIZE (1u << JIT_JC_BITS)
    /* 16 bytes, for the same reason as DTlbEntry: the inline probe scales
     * the index by a shift. */
    struct JCEnt { u64 pc; const u8 *code; } jcache[JIT_JC_SIZE];

    const u8 *epilogue_rx;      /* generated blocks jump here to exit */
    u32 (*enter)(struct JitEnv *env, const u8 *code_rx);   /* returns exit id */

    /* Code cache. rw == rx unless the W^X fallback dual-mapped a memfd. */
    u8 *cache_rw, *cache_rx;
    u8 *ptr, *end;              /* bump cursor / limit, in the RW view */
    u8 *blocks_start_rw;        /* flush resets ptr here (thunks precede it) */
    size_t cache_size;

    JitTables *tables;          /* owns the arrays the next pointers name */
    JBlock **hash;
    JBlock **pages;
    JBlock *arena;
    u32 nblocks;
    JEdge *edges;
    u32 nedges;
    JFixup *fixups;
    u32 nfixups;
    u32 flush_count;            /* invalidates jit_run's chaining pointers */
    unsigned long inval_gen_seen;

    /* Self-modifying-code thrash guard: a direct-mapped count of how often
     * each guest page has been invalidated. A page rewritten in a tight loop
     * (each rewrite = IC IVAU = drop + retranslate) is run purely
     * interpreted instead, so retranslation storms can't dominate. */
#define JIT_THRASH_SLOTS 64
#define JIT_THRASH_LIMIT 32
    struct { u64 page; u32 count; } thrash[JIT_THRASH_SLOTS];

    JReloc *reloc;              /* NULL unless the persistent cache is on */
} JitEnv;

/* A rel32 to the shared epilogue thunk, or the imm32 exit id (block index << 1
 * | chain slot) of exit slot 0 or 1. Everything else in an x86-64 block is
 * position independent: helpers and the D-TLB come through JitEnv. */
enum { JREL_EPI = 0, JREL_EID0 = 1, JREL_EID1 = 2 };

_Static_assert(sizeof(struct JCEnt) == 16,
               "the jump cache is indexed by generated code with a shift");

extern __thread JitEnv g_jit_env;

/* Emission cursor. rw is where bytes are written, rx the address the same
 * bytes will execute at; they advance in lockstep (branch displacements are
 * computed against rx). Overflow is latched, never trapped. */
typedef struct Emit {
    u8 *rw;
    u8 *rw_end;
    const u8 *base_rx, *base_rw;    /* one address in both views */
    int overflow;
} Emit;
static inline const u8 *emit_rx(const Emit *e) {
    return e->base_rx + (e->rw - e->base_rw);
}

/* ---- backend surface (backend_x86_64.c) ---- */

struct IRBlock;

int  be_available(void);
/* Emit the enter/exit thunks once per cache; sets env->enter/epilogue_rx. */
void be_emit_thunks(Emit *e, JitEnv *env);
/* Emit a whole block (entry safepoint, body, exit stubs). Fills b->exit_*.
 * Returns 0, or -1 on emission-buffer overflow (caller retries smaller). */
int  be_emit_block(Emit *e, JitEnv *env, JBlock *b, const struct IRBlock *ir);
/* Rewrite chainable exit `slot` of b to jump straight to target_rx, and the
 * inverse (restore the dispatcher stub). Same-thread only. */
void be_patch_chain(JitEnv *env, JBlock *b, int slot, const u8 *target_rx);
void be_unpatch_chain(JitEnv *env, JBlock *b, int slot);
/* Can this host inline the given IRO_VOP class for this insn word?
 * (Per-host fidelity/capability table; 0 = keep the exec_fpsimd helper.) */
int  be_vop_ok(unsigned vclass, u32 insn);
/* Make [rx, rx+len) (written via rw) visible to instruction fetch. */
void be_flush_icache(const u8 *rx, const u8 *rw, size_t len);
/* Record one inline memory access for bus-fault recovery (see JFixup). */
void be_fixup_add(JitEnv *env, u32 fast_off, u32 slow_off);
/* Host capabilities and codegen knobs that change the emitted bytes. */
u64  be_codegen_caps(void);

/* ---- helpers called from generated code (jit.c) ---- */

u32 jit_exec1(CPU *c, u64 pc, u32 insn);
u32 jit_exec1_ic(CPU *c, u64 pc, u32 insn);

/* Memory slow paths. desc packs the access shape (see jit.c). Each sets
 * cur_insn_pc = pc for a precise fault and returns 1 if the access faulted
 * (block must exit), 0 on success (result already committed to CPU state). */
u32 jit_ld(CPU *c, u64 va, u64 pc, u32 desc);
u32 jit_st(CPU *c, u64 va, u64 val, u64 pc, u32 desc);
u32 jit_ldv(CPU *c, u64 va, u64 pc, u32 desc);   /* into c->v[rt] */
u32 jit_stv(CPU *c, u64 va, u64 pc, u32 desc);   /* from c->v[rt] */

/* Memory-access descriptor bit layout (shared by frontend, backends, jit.c). */
#define MDESC_RT(d)    ((d) & 31)
#define MDESC_SZLOG(d) (((d) >> 5) & 3)          /* 0=1B,1=2B,2=4B,3=8B */
#define MDESC_SIGN(d)  (((d) >> 7) & 1)          /* sign-extend (loads) */
#define MDESC_IS64(d)  (((d) >> 8) & 1)          /* result width */
#define MDESC_VSZL(d)  (((d) >> 9) & 7)          /* vector byte-log: 0..4 = 1..16B */
#define MDESC_TMP(d)   (((d) >> 12) & 1)         /* loads: RT field is an IR temp
                                                  * index; commit to tmp_spill[RT]
                                                  * (LDP's all-or-nothing halves) */
#define MDESC_MAKE(rt, szlog, sign, is64) \
    ((u32)((rt) | ((szlog) << 5) | ((sign) << 7) | ((is64) << 8)))
#define MDESC_MAKEV(rt, vszlog) ((u32)((rt) | ((vszlog) << 9)))
#define MDESC_TMPBIT   (1u << 12)

#endif /* A64_JIT_PRIV_H */
