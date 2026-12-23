# The optional JIT (`--jit`)

The emulator is an interpreter by default. Passing **`--jit`** turns on a
translating JIT that compiles guest AArch64 basic blocks to native host code.
It exists for x86-64 hosts; on any other host (or under a
per-instruction debug flag) `--jit` prints a notice and the interpreter runs
instead. The interpreter stays the source of truth: anything the translator
does not handle natively is executed by calling `exec_a64`, and the whole
differential test suite must pass with `--jit` on (`make test-jit`).

The core (`src/core/`) is a diffable copy of the sibling system emulator and is
**not** touched. The JIT lives entirely in `src/jit/` plus a handful of small
hooks in the editable files (run-loop rung, option parsing, mm invalidation
hooks, the signal catcher, thread/fork lifecycle).

## What you get

Measured on an x86-64 host with small static AArch64 kernels
(`tests/bench/`), wall-clock vs. the interpreter:

| kernel   | speedup | notes                                       |
|----------|---------|---------------------------------------------|
| int_alu  | ~16×    | register-bound ALU + data-dependent branches (lazy-flag windows keep NZCV in host flags across the loop body) |
| strops   | ~14×    | glibc strlen/memchr/strcmp/memset/memcpy (string-idiom vectors, DC ZVA; ~2× faster than qemu) |
| fpvec    | ~11×    | scalar FP recurrence + vectorized byte loop (inline FP/SIMD incl. FMA and conversions, V-register cache; ~2.5× faster than qemu) |
| calls    | ~8×     | recursion + indirect calls (block chaining, jump cache) |
| lockping | ~7×     | pthread mutex ping-pong + LSE fetch-add (inline atomics; faster than qemu) |
| memops   | ~3×     | pure load/store/pointer-chase (softmmu-bound: a table walk per access is the price of decoupled guest VAs; qemu-user pays none) |

Real workloads land near the top of that range once translation warms up:
`gzip` and `find` over a Debian rootfs retire **99.9%+ of their instructions
natively** (`A64_JIT_STATS`, below).

Run `tests/bench/run_bench.sh ./arm64chroot` to reproduce (also times
`qemu-aarch64` for scale). `A64_JIT_MB=N` sets the per-thread code-cache
size (default 128, max 128).

## Architecture

**Pipeline.** For each guest basic block, on first execution:
`mem_ifetch` → `pd_fill` (the predecode classifier, reused as the JIT's
decoder) → a small linear IR (`src/jit/ir.h`) → one backward liveness pass
(dead-flag elimination, producer/consumer flag fusion) → single-pass emission
with greedy per-block register allocation (`backend_x86_64.c`). Anything the frontend does not recognize becomes a call to
`exec_a64` (`IRO_CALL1`), exactly the `PD_GENERIC` fallback the interpreter's
fast path already uses.

**Translation unit.** A basic block: it starts at a jump target and ends at
the first branch, system instruction, or unrecognized group-0xa/0xb encoding;
it is capped at 128 instructions and **never crosses a 4 KB guest page** (the
invalidation granularity). Direct branches are chained block-to-block by
patching the exit jump after the successor is first translated; indirect
branches (`BR`/`BLR`/`RET`) probe a per-thread guest-pc → host-code cache. An
empty entry there holds a pc that indexes another slot, so no target matches it,
address 0 included (`tests/fixtures/nullbranch.c`).

**Per-thread everything.** Each guest thread has its own `JitEnv`: code cache,
block table, chain-edge list, jump cache, and D-TLB view. There are no locks in
the JIT runtime and generated code is never written by another thread. This
mirrors the interpreter's per-thread `g_pdcache` / `g_dtlb` design; the cost is
that a heavily-threaded guest re-translates hot code per thread.

**Registers and flags.** Guest GPRs live in the `CPU` struct between blocks and
are cached in host registers within a block (a pinned register holds `CPU*`,
another holds `JitEnv*`). Guest V registers are cached the same way — a
second block-local LRU allocator over a disjoint host vector-register pool
(`xmm5`–`xmm15`, leaving the low scratch registers alone), with `c->v[]` as their home between
blocks; the inline vector/FP recipes read operands and commit results through
it (`A64_JIT_NOVRA=1` disables it). Guest `NZCV` maps onto host condition flags:
the backend keeps a producer's flags in `EFLAGS` and materializes the architectural
`NZCV` word only when it must, inverting the carry sense on subtraction (ARM `C`
= NOT x86 borrow). It looks *through* flag-transparent ops (moves and
the non-flag ALU forms) to decide a producer's fate: if a `cc`-consumer or an
exit will read the flags first they stay live in host flags. A load, store or
atomic counts as an exit here: if it faults, the signal frame shows `NZCV`
(`tests/c/nzcvframe.c`). The backend
even emits `lea`-based `ADD/SUB` so a `SUBS; …; B.cond` window never leaves
`EFLAGS`. If an `S`-op will redefine them unread first, the recompose is
skipped entirely.

`ADC/ADCS/SBC/SBCS` (and the `NGC` aliases) consume the guest carry inline:
the backend recovers `CF = C` (or `!C` for the `sbb` forms, since
ARM `SBC = a + ~b + C`) from whichever lazy-flag state is live — for a
`SUBS; SBCS; …` multi-precision chain that costs no setup at all — then `adc`/
`sbb`, whose carry-out and overflow are exactly the ARM `C`/`V`, so the chain
stays live in `EFLAGS` end to end.

**Inline softmmu.** Loads and stores inline the interpreter's per-thread D-TLB
probe (`jit_dtlb_base()`; 1024 entries, shared with `translate()`). The fast
path is probe + access only — operands and results stay in allocated host
registers, and the page-cross gate is folded into the tag compare (the compare
uses the *last* byte's page against the tag stored for the first byte's, so a
crossing access simply mismatches). All sync cost lives in the slow branch:
it stores the dirty register snapshot, calls the helper (`jit_ld`/`jit_st`/…,
the full `translate()` path with the faulting PC baked in), and reloads the
call-clobbered mappings, so both paths converge on the same allocator state
and exceptions stay precise. Misses, permission failures, page crossings and
top-byte-tagged pointers all take that branch.

Coverage is the full load/store map, not just the predecoded common forms:
every addressing mode (unsigned/unscaled/pre/post-index, register-offset,
literal) for every width and signedness, integer and SIMD alike; the pair
forms including `LDPSW`, the non-temporal pairs and S-register pairs; and
contiguous `LD1/ST1` multiple-structure (1–4 registers, immediate or register
post-index). Integer `LDP`'s all-or-nothing register commit is preserved by
loading into IR temps and committing after both halves succeed, and a
base-clobbering `ldr x2, [x2, #8]!` resolves writeback-wins exactly like the
interpreter. `DC ZVA` — glibc memset's bulk path (DCZID advertises 64-byte
blocks) — inlines as eight zero stores through the same write probe, which
also keeps the self-modifying-code rules intact.

An access based on SP first checks that SP is 16-byte aligned (`IRO_SPCHK`, a
test and a branch to the interpreter, which raises the fault). A block checks
once: an adjustment of SP by a multiple of 16 keeps what is known, and any other
write to SP, or a helper call, forgets it.

A run of consecutive integer loads or stores off the same (unclobbered) base
register with constant offsets — `LDP`/`STP`, prologue/epilogue spill runs,
`DC ZVA`'s eight stores — **shares one D-TLB probe**. The span check folds
into the same last-byte tag compare: the probe compares the page of the whole
run's last byte against the tag stored for the first's, so any page crossing of
the span mismatches and takes the slow route, where the accesses re-run through
their helpers in program order (a fault at access *j* leaves accesses `< j`
committed and *j*'s destination unwritten, exactly the interpreter's rule).
`A64_JIT_NOFUSE=1` disables the sharing.

**Inline atomics.** LDXR/LDAXR record the exclusive monitor and STXR/STLXR
resolve it with a host compare-and-swap against the recorded value (the
interpreter's SMP-correct scheme, inlined); LSE `LDADD/LDCLR/LDEOR/LDSET/SWP/
CAS` become host lock-prefixed RMW ops, `LDSMAX..LDUMIN` become compare-and-swap loops with a
compare-select at the access width, and `LDAR/LDAPR/STLR` become
single-copy-atomic ordered accesses. Guest `DMB/DSB` emit one host fence
inline, and `MRS/MSR TPIDR_EL0` (TLS) is a CPU-struct move — none of these
end the block anymore. Any misaligned or TLB-missing atomic re-runs the
whole instruction through `jit_exec1`. `CASP/LDXP/STXP` stay helpers.

**Inline vector / scalar FP.** The interpreter computes FP with host C
`float`/`double`, so host FP instructions match it on the same host — with
one caveat: when an operation *produces a NaN* (NaN inputs, `inf×0`,
`inf−inf`, `0/0`), the result bits depend on the compiler's operand ordering
inside the interpreter (and, for the FMA family, on gcc having CSE'd `n*m`
across the four forms, which defeats `-ffp-contract`). FP **arithmetic** is
therefore *NaN-gated*: the inline code computes the result, and a NaN result
discards it and re-runs the instruction in the interpreter — every non-NaN
result is order-independent IEEE arithmetic and stays inline. The gate makes
the equivalence robust against toolchain changes; `tests/run_consist.sh`
(random bit patterns through every inline FP class, jit vs. interpreter on
the same host) enforces it.

**Flush-to-zero withdraws the sensitive classes.** The equivalence above is
"host FP == interpreter FP", and `FPCR.FZ`/`FZ16` break it: the x86-64 host
has no equivalent mode to lean on. The first time a thread's
guest sets either bit the code cache is dropped and every class that unpacks
or rounds an FP value (`vop_fpcr_sensitive()` in `ir.h` — everything but the
bit moves, the integer classes and int→FP conversion) goes back to the
`exec_a64` helper. `jit_exec1` ends the block when it sees the write, so no
already-translated inline FP runs after it; the decision is sticky, so a guest
that toggles the mode pays the flush once rather than on every toggle. The
cost lands on exactly the programs that asked for speed — `-ffast-math`
startup code sets `FZ`. Measured on the `fpcr_ftz` workload: 12% of retired
instructions take the helper. `vop_fpcr_blocked()` (`ir.h`) is the single
predicate.

Being NaN-gated and being in `IRBlock.ninsns` are mutually exclusive. The
slow arm re-runs the instruction through `jit_exec1`, which counts what it
executes, so a gated class that is *also* in `ninsns` has the exit stub count
it a second time — it retires once and counts twice. `vop_self_counted()`
(`ir.h`) is the single predicate the frontend and the backend consult, and
it takes the instruction word rather than just the class because `VC_F1` is
only partly gated: FSQRT is (a negative operand is an invalid operation and
the host's DefaultNaN has the wrong sign), FMOV/FABS/FNEG are pure sign-bit
ops that never need the interpreter. `tests/fixtures/icount_gate.S` pins it,
built twice from one source so the only difference is whether the gate fires.

Inlined per the backend's fidelity table (`be_vop_ok`):

- **integer vectors**: bitwise (AND/BIC/ORR/EOR/BSL/BIT/BIF), ADD/SUB, MUL,
  all register compares (CMEQ/CMGT/CMGE/CMHI/CMHS/CMTST) including the 64-bit
  lane forms and compares with zero, MIN/MAX (both signs), pairwise ADDP and
  MIN/MAX-P (glibc's strlen/memchr inner loop), across-lanes ADDV/MINV/MAXV,
  ABS/NEG/NOT, CNT/RBIT/REV, S/UADDLP, XTN(2), shifts by immediate including
  the accumulating S/USRA, the narrowing SHRN(2) and widening USHLL/SSHLL(2),
  MOVI/MVNI, DUP/INS/UMOV/SMOV lane moves. The vector MUL/reductions/64-bit-
  compares/byte-shifts and the `pshufb`-based CNT/RBIT/REV are open-coded,
  some gated on SSSE3/SSE4.1/SSE4.2 (`__builtin_cpu_supports`, forced off by
  `A64_JIT_SSE=2`) with a helper fallback on older CPUs.
- **scalar AdvSIMD** (`0x5E`/`0x7E` D-form): integer ADD/SUB and the six
  compares, and the shifts SHL/SSHR/USHR plus the accumulating SSRA/USRA —
  glibc/gcc emit `add d,d,d` + `usra` shapes in hash/checksum loops.
- **vector FP**: FADD/FSUB/FMUL/FDIV/FABD and FADDP (NaN-gated), FMLA/FMLS
  fused exactly like the interpreter's `__builtin_fma` (needs **FMA3** —
  `vfmadd231ps` — and declines to the helper without it), and the mask
  compares FCMEQ/FCMGE/FCMGT/FACGE/FACGT. The two-register-misc FP page
  inlines too: FABS/FNEG (pure sign ops for the double form; the single form
  is gated because the interpreter's widen-through-double quiets SNaN lanes),
  FSQRT, the FCMxx-#0 masks, and every FRINT mode via SSE4.1 `roundps`
  except FRINTA (no ties-away encoding), with FRINTX/FRINTI gated on
  `FPCR.RMode == RN`, because their immediate names the mode. The
  arithmetic needs no gate: `fpcr_host_sync()` keeps the host's own rounding
  mode on the guest's, for native code and interpreter alike. The `.2s` forms
  run the packed operation on the low half repeated, so that a lane the guest
  did not ask for cannot raise an exception flag. The
  by-element FMLA/FMLS/FMUL broadcast the element with `pshufd` and use
  `mulps`/FMA3. The FMULX/FRECPS/FRSQRTS step family and FRECPE/FRSQRTE
  keep the helper.
- **scalar FP**: FADD/FSUB/FMUL/FDIV/FNMUL, the FMADD/FMSUB/FNMADD/FNMSUB
  family — fused through FMA3 231-forms with the addend preloaded, helper
  without FMA3 — FSQRT/FABS/FNEG/FMOV(+imm, +gpr), FMAX/FMIN(NM) (`maxsd`
  *is* the interpreter's ternary), FCMP/FCMPE, FCCMP/FCCMPE, FCSEL, every
  scalar FRINT mode (same FRINTA and RMode rules as the vector forms), and the
  conversions SCVTF/UCVTF, FCVTZS/FCVTZU and FCVT S↔D. FCVTZS/FCVTZU NaN-gate
  to 0 before the saturation clamps, matching the interpreter's architectural
  `FPToFixed(NaN) = 0`. The rounding-variant conversions (FCVTNS/…),
  fixed-point forms and everything saturating stay helpers. Of the scalar
  AdvSIMD FP pages, pairwise ADDP.d and FADDP and the S/D by-element forms
  (element load by offset + `mulss`/FMA3, FMULX declined) inline.
- **half-precision (FP16)**: the FCVT half↔single/double converts (and
  FCVTL/FCVTN) inline on the base ISA, always. The half arithmetic surface
  widens each half operand to single through **F16C**, computes, and narrows
  back (`cpu_has_f16c`, disabled together with the rest of the SSE surface
  by `A64_JIT_SSE=2`). As with the s/d forms, half `FMAX/FMIN(NM)`, the
  MIN/MAX-flavored pairwise reductions and the half FRINT modes stay
  interpreter helpers.

**Finding what still falls back.** `A64_JIT_STATS=1` (or `=/path/to/file`)
counts every instruction executed through the `exec_a64` helper and dumps the
top offenders by exact instruction word at process exit — feed the words to a
disassembler. This is how each round's inlining list was chosen (`memops`'
last two residuals — a scalar-`D` integer `add` and a `usra` — drove round 4);
`gzip` and `find` retire ≥99.9% of instructions natively (the remainder is
`SVC`).

## Correctness model

**Precise state.** Guest state is fully synced to the `CPU` struct at every
block boundary and before every point that can fault or call a helper. The
faulting instruction's own destination is not written early (the interpreter's
restart rule), and base-register writeback is ordered after the access. Guest
PC is never tracked per instruction — every exit/helper/slow-path gets the
exact `cur_insn_pc`/`pc` baked as an immediate. In particular, a block's
entry **safepoint restores `c->pc` to the block start** before exiting, because
a direct chain jump into the block bypassed the predecessor's PC write.

**Signals.** The host catcher enqueues the guest signal and sets the thread's
`interrupt` flag (async-signal-safe: one TLS store). Generated code checks that
flag at every block entry, so delivery latency is bounded by one block; the
actual delivery happens only from `emu_loop`, from consistent state, so
`rt_sigreturn` and `sigaltstack` are unchanged. `jit_run` clears the flag
before it enters a block, so it first asks what the flag stood for
(`emu_callout_due`: a deliverable signal, a tracer's kick, an `execve`
call-out) and returns to the loop if the answer is yes. A signal caught while
the thread was in the emulator's own code, after the loop's delivery point had
looked, used to be cleared away with the flag, and a thread spinning in a block
chained to itself then went on spinning until some other signal arrived
(`tests/c/sigpaced.c`).

**Self-modifying / remapped code.** The guest must execute `IC IVAU` before
running written code (this CPU advertises `CTR_EL0.{DIC,IDC}=0`), so the JIT
intercepts `IC IVAU` and invalidates the affected page's translations — the
same architectural signal `__builtin___clear_cache` emits. Its operand is a raw
guest register, so it is treated like any other guest VA: the TBI0 top-byte tag
is stripped (a tagged code pointer must still flush the page it really names),
and an address outside the guest address space — which can hold no translation —
is ignored instead of indexing the code-page bitmap past its end. Mapping changes
(`munmap`/`mprotect`/`mremap`/map-over) call `jit_invalidate_range` from
`mem.c`, and so does a `madvise` discard (`MADV_DONTNEED`/`MADV_FREE`, in
`sys_mm.c`): it changes what the bytes *are* — zeroes for anonymous memory,
the file's own code for a patched private file mapping — and a kernel owes
the guest coherence for that with no `IC IVAU` on its part, the pages being
faulted in afresh. Left out, a block translated from the discarded code went
on running it where the interpreter took the zeroed page's SIGILL
(`tests/fixtures/madvcode.c`). A global sticky "this page ever held code"
bitmap decides whether other threads must be interrupted. Each thread drops its own affected blocks at
a safepoint and re-syncs its D-TLB (generated fast paths skip the interpreter's
per-access generation check — the retired-backing quarantine in `mem.c` keeps a
stale hit benign, exactly as for the interpreter). Dropping a page purges only
the indirect-branch jump-cache entries whose target lies on it, not the whole
cache, and a range too wide to visit page-by-page (a large `munmap`) is dropped
by walking the bounded block arena rather than flushing every translation — so a
data-region unmap no longer evicts unrelated hot code. A page rewritten in a
tight loop trips a **thrash guard** and is run purely interpreted, so a
self-modifying loop cannot dominate the translator (e.g. `tests/c/smc.c` runs
at interpreter speed rather than retranslating every iteration).

The code cache itself is a bump allocator with no partial eviction: an arena,
edge-pool, or cache overflow flushes all translations at once (`jit_flush_all`),
which `qemu-user` does for the same reason — partial reclaim would need cache
compaction or region invalidation plus unpatching every incoming chain edge,
disproportionate to a flush that, at the 128 MiB default per-thread cache
(`A64_JIT_MB`) and 262144-block arena, is rare and cheap to re-warm. At 32
MiB the XSH test runner, whose threads need about 120k blocks (80 MiB) each,
flushed 1307 times in one run of its corpus and translated 89.0M blocks; at
128 MiB it flushes 17 times and translates 23.9M. Only pages that hold
translations are resident. `A64_JIT_STATS=1` reports the blocks translated and
the flushes by cause (arena, edge pool, code bytes, invalidation, exec, FP
mode); `tests/run_jitcache.sh` pins the capacity.

A fork child never reuses its parent's translations, so the code cache and the
tables are `MADV_DONTFORK`: fork neither copies their page tables nor leaves
them copy-on-write in the parent.

**Plain stores to code are not instrumented.** A guest that rewrites code and
skips `IC IVAU` is architecturally undefined on this CPU (as on real hardware);
if some real-world guest ever needs it, a store-side code-page check can be
added behind a flag.

## Host W^X / Android

The code cache is first allocated as anonymous `PROT_READ|WRITE|EXEC`. Where a
host forbids that (SELinux `execmem`, common on Android app processes), it falls
back to a `memfd_create` dual mapping (a writable view + an executable view of
the same pages; the descriptor is closed as soon as both are mapped — guest fd
== host fd, so one the emulator kept would be a number the guest sees). If
neither works — `memfd_create` may itself be seccomp-blocked
on old Android, which the process-lifetime SIGSYS net turns into `-ENOSYS` —
`--jit` warns once and the interpreter runs. Any new raw syscall here is subject
to the same Android Oreo allow-list audit as the rest of the tree.

## Persistent translation cache (experiment, x86-64 hosts)

`A64_PCACHE=<absolute dir>` (with `--jit`) reuses translated blocks across processes.
Off by default; `A64_PCACHE_STATS=1` prints hit, miss and size counts at exit;
`A64_PCACHE_VERIFY=1` translates every hit afresh at a different cache position
and aborts unless the relocated cached bytes equal them.

Only blocks inside the program image and its interpreter are cached. A block
is a function of its pc, the guest words it was decoded from, the thread's FP-mode
set, the host capabilities and codegen knobs, and the emulator build, plus its
position in the code cache. Position enters in two places only: the rel32 to the
epilogue thunk and the exit id (block index and chain slot) each exit stub
returns. The backend records those sites (`JitEnv.reloc`); everything else
(helpers, the D-TLB, `CPU*`) comes through `JitEnv` registers. Blocks are stored
unchained and chained afresh.

- **Files.** `<dir>/<build+host key>-<image>/<hash>.seg`: immutable segments, each a
  header, a pc hash table and checksummed entries holding the words, code,
  relocation sites and fault fixups. Writers publish by rename; at exit a process
  writes the blocks it translated, and merges and deduplicates when four or more
  segments exist.
- **Key.** A hash of the emulator executable's content, `be_codegen_caps()` (CPU
  features and fuse/VRA knobs), `A64_JIT_PDMAX/SLOWMEM/SSE`, and the format. The image
  is the guest path, size and mtime, which only partitions: a hit also needs the live
  guest words to equal the stored ones (and the FP-mode set), so a rebuilt or
  patched binary misses instead of running stale code.
- **Trust.** The cache is host code that the emulator runs, so the directory must
  stay out of guest reach. When the rootfs is not `/`, a cache root inside the rootfs
  or inside a read-write `--bind` source (checked after resolving `..` and symlinks
  in the parent directory) is refused with a message and the run proceeds uncached,
  because the guest could write the native code the emulator would then run; a
  read-only bind is allowed. With rootfs `/` the guest already has the invoker's
  filesystem access and nothing is checked. The root, the partition and every segment must be owned by the effective
  uid and not group- or other-writable, and are opened without following symlinks;
  anything else is refused (a bad root or partition disables the cache with a
  message, a bad segment is skipped and counted). Entries are copied out of the
  mapping, bounded and checksummed before use. The checksum catches corruption,
  not forgery: whoever can write the cache as this uid can already run code as
  this uid.
- **Truncation while mapped.** Segments are mapped, not copied: copying a 9 to 40 MB
  segment at every start would cost about as much as the translation it saves. The
  size is checked against the header before mapping, and the emulator never
  truncates or rewrites a published segment (it renames new files in and unlinks
  old ones, which leaves live mappings valid). A SIGBUS therefore needs the owner
  to truncate a published segment under a running process, which the ownership
  rule already puts outside the threat model. An I/O error on the cache's file
  system (a failing disk, a network file system that drops) can also raise SIGBUS
  on a mapped page, as it can for any mapped file; keep the cache on a local
  file system.
- **Lifecycle.** The root is bounded by `A64_PCACHE_MAX_BYTES` (default 1 GiB).
  A process that wrote a segment then sums every segment under the root and unlinks
  the least recently used first (by mtime, never the one just written), removes
  partitions it empties, and removes temp files older than an hour. A rebuilt
  emulator or guest (new content hash or mtime) starts a new partition; the old
  one is no longer used, so it ages out. Loaders refresh a segment's mtime at most once an hour, so a segment in
  use is not evicted for being old. Within a partition, four or more segments are
  merged into one. The exit-time merge allocates and writes outside the lock that
  guards the recording buffer, so threads still running do not wait on it.
- **Not covered.** Code outside the program image and interpreter (dlopen,
  `ld.so`-loaded libraries), and fsync (a torn file fails its checksum).

## Testing

- `make test-jit` first runs `tests/run_consist.sh` (random-input FP
  consistency, jit vs. interpreter on the same host — the FP corner semantics
  are host-C by design and have no qemu oracle) and `tests/run_pcache.sh`
  (persistent cache, x86-64 hosts: cold, warm and verify-mode runs of a small
  corpus equal the uncached run, including a threaded guest, a fork-and-exec
  chain and a dynamically linked guest; self-modifying code and a rebuilt binary
  of the same size and mtime, each changing a word that is not the first of its
  block; FP-mode switches mid-run; a cache recorded under another codegen knob
  is not read; verify mode aborts on a re-sealed forged segment; damaged,
  group-writable and symlinked segments, partitions and roots fall back; a
  cache inside the rootfs or a writable bind is refused; concurrent writers;
  variants compact; the size bound evicts), then the entire
  differential suite (bit-exact vs. `qemu-aarch64`) with `--jit` on, through a
  wrapper script. `tests/asm/round3.S` and `tests/asm/round4.S`
  are the targeted vectors for everything inlined in rounds 3–4 (addressing
  forms, bitfields, DC ZVA, LSE min/max, the vector classes, scalar SIMD,
  the ADC/SBC family through every x86 flag state, and fused-run page
  straddles). `tests/fpconsist.c` additionally exercises cached-operand
  NaN-gated FMLA.
- `make test` (interpreter) must stay green: the JIT only adds a run-loop rung
  and leaves the default path untouched.

Debug/bisection knobs (all off by default):

- `A64_JIT_STATS=1` (or `=/path`) ranks the instruction words still run through
  the `exec_a64` helper (above).
- `A64_JIT_DUMP=<prefix>` writes every translated block into a sparse image of
  the code cache (`<prefix>.<pid>.<tid>.code`, file offset = cache offset, so a
  disassembly's jump targets line up) plus a `.map` line per block (pc, offset,
  guest words) for `objdump -b binary`.
- `A64_JIT_PDMAX=N` forces every predecode op with id > N through the helper
  instead of native codegen — it bisects a codegen bug to a single instruction
  class. The raw-word `fe_*` families (atomics, FP/SIMD, load/store extras,
  bitfields, LD1, RBIT, ADC/SBC) are gated by pseudo-ids just above `PD_NOPS_`
  in that same order.
- `A64_JIT_SLOWMEM=1` forces every inline memory op (and fused run) down its
  slow helper branch — it separates fast-path codegen bugs from the surrounding
  register-sync machinery.
- `A64_JIT_NOVRA=1` disables the V-register cache (recipes load/store `c->v[]`
  per op); `A64_JIT_NOFUSE=1` disables D-TLB probe sharing;
  `A64_JIT_SSE=2` forces the SSE2-baseline capability answers (which
  also disables the F16C half-precision path). Each isolates its feature's
  codegen from the rest, and the full suite must pass under every one.
