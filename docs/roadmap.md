# Roadmap

Owner direction, 2026-12-21: stop investing in RAX and pursue a specialized,
Rust-first derivative of arm64emu-user, forked as a Tier 2 research project
rather than designated a production translator. Evidence for the decision is
the S0/S1 shootout in Stuff,
[docs/arm64-emulation.md](https://github.com/laputa-systems/stuff/blob/main/docs/arm64-emulation.md).

Primary metric: **successful arm64 tests per CPU-hour** on the fleet corpus.
A test counts only when its result matches native arm64.

## Status

Phase 1 (2026-12-21) repaired the initial blockers, added a native reference and
instrumented startup. The work landed in PRs #2 to #5. Measurements were taken
on a 32-core x86_64 host at load1 22 to 25, inside a memory-capped cgroup.
Native arm64 references came from Alpine 3.22 in Docker on an Apple M1 Max
(kernel 7.3.7) and from `ubuntu-24.04-arm` CI.

### Blockers

| Blocker | Outcome |
|---|---|
| `xsht test` SIGSEGV | Fixed. Guest threads ran the emulator's handlers on musl's 128 KiB default thread stack, and one `openat` through the path resolver needs more than that. Guest threads now get an explicit 8 MiB stack. Test: `tests/c/threadstack.c`. |
| XSH applets fail with `linux-capabilities: Invalid argument` | Fixed. `prctl(PR_CAP_AMBIENT)` fell through to EINVAL, and it now passes through to the host. Test: `tests/c/capambient.c`. |
| `fchmodat2` | Implemented. Test: `tests/fixtures/fchmodat2.c`, against recorded Linux 7.3 answers because Ubuntu 24.04's qemu-user answers ENOSYS. |
| Silent fallbacks | Each unsupported syscall, ioctl, prctl or flag is reported once on stderr. `--strict` (`A64_STRICT=1`) exits 70 at the first one. There is no QEMU fallback. Test: `tests/fixtures/unsupported.c`. |
| Crabc failures | Failures where native passes dropped from 30 to 14. The open classes are listed below. |
| `xsht` SIGILL under `-j` | Fixed by implementing FEAT_DIT; see XSH below. |
| XSH suite | Runner works; the measured emulated run is a stride sample. Full emulated qualification remains pending. `openat2` is the dominant failure; see XSH below. |

### Crabc correctness

Crabc (crabc-rs at `4162c56`) has 827 test results natively. Every
runner executed the same static aarch64 binaries from the crate directory,
and `bench/corpus/compare.sh` lists the tests that pass natively and fail
or never report under each emulator:

| Runner | ok | failed | Fails where native passes |
|---|---|---|---|
| native arm64 (M1 Max, Docker, seccomp unconfined) | 816 | 9 | n/a |
| arm64chroot `-j` | 803 | 17 | 15 (10 fail, 5 never report) |
| qemu-aarch64 (user mode, no binfmt) | 768 | 52 | 47 |

The arm64chroot run predates the `recvfrom` `MSG_TRUNC` fix; with it the
socket transport binary passes 19 of 19, which leaves 14.

The qemu-user failures, by cause:

- 31 tests re-execute the test binary for an isolated child and get ENOEXEC.
  Without binfmt registration, which fleet policy prohibits, the kernel
  cannot run an aarch64 image. arm64chroot runs execve in-process.
- 4 directory tests get ENOMEM where the kernel answers EINVAL for a small
  getdents buffer.
- remap_file_pages (2) and the SO_COOKIE option (2) are unimplemented, and
  one test each fails on an auxv entry reported as 0, the full signal mask
  word, and an empty mmsg batch (EFAULT).
- 2 tests depend on `/proc/<pid>/task/<tid>/syscall`, the same class that
  arm64chroot fails below.
- 2 sync tests time out on the busy host, as they do under arm64chroot.
- 1 unit test of the library itself fails only under qemu.

Open arm64chroot classes, each with its root cause and next step:

| Class | Tests | Root cause | Next step |
|---|---|---|---|
| openat2 | 4 | Not implemented. | Add the `RESOLVE_*` flags to the path.c resolver. |
| `/proc/<pid>/task/<tid>/syscall` | 3 | The file reads EACCES, so a test cannot see a sibling blocked in a syscall. | Synthesize it from the guest syscall number and arguments the emulator holds. |
| signalfd and guest RT signals 63/64 | 2, plus a hang | Guest signals 63 and 64 are remapped on the host. sigtimedwait finds them, but signalfd reads EAGAIN. | Make signalfd consult the emulator's remapped-signal queue. |
| prlimit on a child | 1 | RLIMIT_NOFILE is virtualized per process, so another process's limit is unreachable and the call returns EPERM. | Publish each process's virtual limits through proctab. |
| sync, syncfs | 2 | Host: a native `sync -f` took 107 s on the loaded host. | None in the emulator; run on an idle host. |

`sched_rr_interval` (2 tests) passes under the emulator but fails natively.

### XSH

The XSH release's `xsht` runs. A sample of the suite ran under three
runners: every tenth of the 1,794 test ids, with the `sync` tests excluded,
two jobs at a time. Native x86_64 is the host build of the same suite, not an
arm64 reference. The full suite natively on arm64 (M1 Max, Docker) gave 8,094
passed, 60 failed, 106 skipped, 1 timeout and 4 cancelled.

| Runner | Passed | Failed | Skipped | Wall |
|---|---|---|---|---|
| native x86_64 | 1,755 | 11 | 28 | 205 s |
| arm64chroot `-j` | 1,593 | 149 | 52 | 2,311 s |
| qemu-aarch64 | 1,722 | 35 | 37 | 3,471 s |

The arm64chroot and qemu runs shared the host, each pinned to its own eight
CPUs. The 149 arm64chroot failures, by cause:

- **81 ENOSYS**, almost all `openat2`, which `xsh`'s file-system root,
  archive and `cp` code uses. Implementing `openat2` is the top XSH
  blocker.
- **17 missing rootfs tools** (`git`, `strace`, `bash`, `zip`,
  `script`, `filefrag`). The corpus rootfs is minimal Alpine; native
  x86_64 had them.
- **15 path-resolution failures** from bind mounts whose target directories
  did not exist in the rootfs. The corpus scripts now create them.
- **36 other**, 8 of which also fail on native x86_64. The rest include
  `dhcp-client` (3), `install` (3), `df`, `ln` and `setpriv` (2 each)
  and the account applets `getent`, `login` and `passwd`. Each needs
  triage against the native arm64 result.

Besides `openat2`, the only feature reported unsupported was
`prctl(PR_SET_PTRACER)` (`0x59616d61`). Next step: pass it through or
model Yama. XSH runs without `--strict` until `openat2` exists, because
strict mode would stop every test that reaches it.

`xsht` executes `mrs x8, DIT` and `msr DIT, #1` whenever Rust's feature
cache reports AES, PMULL and SHA2, without checking for DIT. The emulator's
CPU model lacked DIT, so the JIT died with SIGILL. FEAT_DIT is now
implemented (test: `tests/c/dit.c`). The guest code would also fault on a
real CPU with those features and no DIT.

### Startup

`A64_PROFILE=1` writes one line per process image. The line gives wall and
CPU time, the loader phases, JIT time and block count, syscall time and
count, and predecode fills. CPU ms, as medians of 15 interleaved rounds:

| Workload | native x86_64 | qemu | arm64chroot `-j` before | after | interpreter after |
|---|---|---|---|---|---|
| hello (static musl) | 0.1 | 3.7 | 10.7 | 1.3 | 0.8 |
| `xsh --startup` | 1.3 | 93.3 | 43.3 | 34.3 | 17.1 |
| xsh, empty script | 1.8 | 136.9 | 52.6 | 43.9 | 19.3 |
| xsh, small script | 3.3 | 287.2 | 103.1 | 91.2 | 63.5 |

Where the time goes:

- **Hello-world startup was emulator setup, not translation.** Proctab
  lookups scanned all 4,096 shared registry entries, about 4,100 minor faults
  and 4 ms. Address-space teardown read the whole 16 MiB level-1 table at
  the first exec, another 3 ms. Both are fixed.
- **Under `-j`, translation dominates XSH startup.** `xsh --startup` takes
  34.6 ms of wall time: 22.1 ms translating 11,582 blocks (about 1.9 µs
  each), 5.4 ms of ELF load (a pread copy of the large image) and 7.7 ms in
  99 syscalls. The small script translates 37,080 blocks in 64.9 ms.
- **The interpreter starts twice as fast**: 15.5 ms of wall time for
  `xsh --startup`.

The next steps follow from this. Tier execution by interpreting first and
translating hot blocks. Make the persistent translation cache the main
startup lever. Map file-backed ELF segments instead of copying them.

### Throughput

Successful tests per CPU-hour (user plus system time of the whole run) on
the XSH sample above:

| Runner | Passed | CPU s | Tests per CPU-hour |
|---|---|---|---|
| native x86_64 | 1,755 | 360 | 17,540 |
| arm64chroot `-j` | 1,593 | 5,008 | 1,145 |
| qemu-aarch64 | 1,722 | 7,274 | 852 |

arm64chroot already delivers 1.34 times qemu's throughput while failing more
tests; qemu spends 1.45 times its CPU. The arm64chroot run peaked at
4.45 GB RSS across its process tree. A test counts here when it passed, not
yet when it matched native arm64; the corpus CI's comparison step is what
will turn this into the primary metric.

### Upstream reports

Drafts are in [upstream-drafts.md](upstream-drafts.md). Upstream has GitHub
issues disabled, and posting any of them needs the owner's consent.

### CI

- `.github/workflows/corpus.yml` runs the pinned corpus natively on
  `ubuntu-24.04-arm`, then under `arm64chroot -j` on x86_64, and compares
  the two. Its first JIT run (50745844406) found:

  | Suite | native arm64 | arm64chroot `-j` | Pass natively, not emulated |
  |---|---|---|---|
  | Crabc | 773 ok, 7 failed | 759 ok, 12 failed | 15 |
  | XSH, every tenth test | 1,599 ok, 156 failed, 39 skipped | 1,464 ok, 277 failed, 53 skipped | 123 |

  Of the 123 XSH tests, 79 fail with ENOSYS from `openat2` and 23 need a
  tool the minimal rootfs lacks; 21 need triage. The 15 Crabc tests are the
  classes listed above. The only features reported unsupported were
  `openat2` and `prctl(PR_SET_PTRACER)`.
- CI no longer runs `make test32-jit`. At the fork point the `sigtramp`
  fixture, which floods a thread with 20,000 signals, takes 34 minutes under
  the i686 interpreter and did not finish in 107 minutes under the i686 JIT,
  so the job hit its 180-minute limit. Upstream's own run on 90fe88c was
  cancelled the same way. Next step: reproduce it in an i386 container, then
  retire the 32-bit host backend with the other out-of-scope platforms in phase 2; do not spend fleet compute repairing it.
- On GitHub's runners (kernel 7.0) every emulator process that lives past
  about 50 ms gains 8 to 9 MB of RSS: pages 0 to 2047 of the shared process
  registry mapping become resident whatever the guest does. It does not
  happen on Linux 7.3 hosts, and transparent huge pages are off for shmem
  there. The `vachurn` fixture now waits past it in both runs. Next step:
  find what touches those pages, since it inflates every short-lived guest
  process on those kernels.

## Revised sequence — owner decision, 2026-12-21

Treat arm64emu-user as a **CPU translation donor**, not an obligation to
preserve its entire Android-oriented Linux personality. The recent fixes
concentrate in path resolution, mount IDs, virtual procfs, signals, ptrace
and process state, not instruction translation. Specialize before porting.
Do not make completion of upstream's general-purpose ABI an entry gate
for the Rust work. Retain a buildable, pinned repaired C reference and its
regressions; it is an oracle, not the target architecture.

### P0 / phase 1 closeout — freeze a repaired reference

- Integrate and verify the relevant open correctness work (#7–#16 at
  the time of this decision) on the exact combined head. Keep the native
  fixtures and tests that expose real semantic gaps; do not grow the legacy
  personality merely to reach universal Linux compatibility. Changes that
  duplicate a kernel-backed alternative can remain reference-only.
- Equalize the native and emulated corpus environment (same ELF bytes,
  rootfs tools, test selection, resources and declared kernel differences).
  Report matching pass/fail/skip/timeout separately, and distinguish emulator
  defects from workload failures and host contention. Run the full XSH and
  Crabc functional corpus, not just the stride sample; any gaps remain
  explicitly classified. Native ARM64 release qualification stays separate.
- Keep musl-host AMD64 interpreter and JIT CI, native ARM64 oracle CI,
  instruction differential tests and deterministic regressions. Use the
  existing admission control on shared hosts. Pin the repaired C reference
  by SHA with a reproducible build and corpus receipt, including known
  limitations; do not postpone architectural work for out-of-scope bugs.

### P0 / phase 2 — specialize and test the Linux personality architecture

Production target: Linux x86_64 musl host (Crabc when qualified), modern
fleet kernel, little-endian AArch64 Linux musl ELF64 guest, static and
static PIE first; dynamic musl ELF follows when a fleet workload needs it.
Retain the fleet's Armv8-A+crypto CPU floor. Capture the M1 Linux guest
feature profile before claiming M1 parity; advertise only implemented
features, with optional extensions selected at runtime. No SVE/SME,
AArch32, additional host backends, Android/Bionic, Windows, Mach-O or
system emulation. Do not register binfmt or silently fall back to QEMU.

- Inventory source, dependencies, build variants, tests and actual
  consumer requirements. Remove unsupported host backends (including
  i686/ARM32), Android/Termux and proot-specific compatibility obligations
  from the production path and CI. Keep historical upstream fixtures and
  the reference revision available, not a permanently maintained second
  product. Avoid removing shared architectural semantics by accident.
- **Kernel-backed personality spike:** use actual Linux namespace/rootfs
  isolation through the fleet's existing approved sandbox mechanism,
  with native VFS, mount and permission semantics wherever feasible.
  Compare a thin Linux ABI adapter with the repaired legacy personality
  using the same pinned AArch64 binaries. Probe real filesystem operations,
  openat2, mount information, fd-relative paths, exec/child processes,
  signals and resource limits. Explicit child execution must work without
  global binfmt; do not change host policy, require privileges on production
  hosts, or assume that an internal chroot is a security boundary. Run
  isolated trials; if a required kernel facility is unavailable, report it
  and keep that lane experimental.
- Distinguish what can genuinely be delegated from what still needs guest
  ABI translation: syscall numbers and layouts, guest pointers, signal
  frames and fault state, TLS, clone/exec lifecycle, guest-visible procfs
  facts, robust futexes and architecture-specific atomics. No fictitious
  success for unsupported semantics.
- **Decision gate:** a kernel-backed vertical slice must match native
  results on the selected filesystem/process witnesses, run XSH and
  Crabc representative workloads without silent fallback, show a smaller
  maintained personality (source, state machines and tests), and report
  CPU time, wall time and memory against the repaired reference. If it
  cannot meet these constraints, retain the working reference and adopt
  only proven delegations; no wholesale rewrite on architectural faith.
- In parallel, assess direct/reserved guest address mapping versus the
  existing soft MMU/D-TLB. Keep the reference memory path until the
  experiment proves guest address-space, protection, mapping, fault,
  shared-memory and code-invalidation semantics. Measure memory-intensive
  kernels, startup, RSS and guest page-size behavior. Reject a fast path
  with weaker correctness or isolation.

### P1 / phase 3 — extract and incrementally port the retained core

- Extract existing `src/core/` decoder and instruction semantics,
  `predecode.c`, guest state, `src/jit/ir.h`, frontend and AMD64
  backend as the donor boundaries; define small testable interfaces for
  memory, ABI and execution lifecycle. Keep the existing C backend and
  interpreter as differential references. No speculative generic IR.
- Port retained slices to Rust incrementally, avoiding a line-for-line
  translation of retired Android and virtual-kernel machinery. Minimize
  dependencies; isolate and document necessary unsafe code and FFI.
  Each merge must preserve native and C-reference instruction/ABI results,
  deterministic faults and the supported workload corpus. Measure build
  time, binary size, startup, RSS and execution throughput per slice.
- One coordinator owns shared state, IR/ABI interfaces and integration;
  one writer per overlapping module. Use existing orchestration/worktrees
  and small tested merges. Parallelize independent tests, decoder/IR,
  memory research, ABI vertical slices and backend experiments; do not
  invent a separate coordination system.

### P1 / parallel research — Forge, cache and tiered execution

Start bounded experiments against stable donor boundaries during phase 2,
rather than waiting for the complete Rust port. Do not make the production
path depend on their success.

- **Forge-build and Forge-DBT are distinct.** Qualify building the Rust
  translator with Forge when a representative Rust slice exists. For DBT,
  lower a small representative subset of the existing linear IR to Forge's
  AMD64 codegen; retain the hand-written emitter. Compare identical blocks
  for final guest state, flags, faults, code size, execution time and
  compile latency (the measured C baseline is about 1.9 us/block).
  Investigate pinned state registers, linking/patching and relocation as
  explicit gaps. Select a fast first tier, optimizing second tier, or AOT
  use only if measurements warrant it; do not start a new backend project
  or broaden Forge's scope without evidence.
- **Persistent translation caching is core R&D.** Prove reuse between
  independent executions of a pinned ELF with relocatable code, correct
  identity and invalidation, host CPU feature and translator-version keys,
  W^X and bounded cache storage. Treat caches as untrusted inputs; keep
  them isolated from unrelated jobs. Exercise ASLR, modified binaries,
  code writes, concurrent use and stale entries. Record cold miss, warm
  hit, startup latency, disk and memory cost, not merely cache hit rate.
- Evaluate interpreter-first/tiered promotion and file-backed ELF mapping
  independently. Use phase-1 instrumentation and profile actual XSH
  process lengths; no assumption that all startup time is translation.
- **Persistent cache prototype (`A64_PCACHE`, x86-64, [jit.md](jit.md#persistent-translation-cache-experiment-x86-64-hosts)).**
  Reusing relocated host code removes about 85% of translation: on `xsh --startup`
  a warm run costs 0.55 times the CPU of `--jit` without it and about the
  interpreter's, a cold run 1.3 times. Caching only the decoded IR could save
  at most the 14% spent in the frontend. Still open: a gate on the fleet's real
  suites, eviction, and code outside the program image.

### P2 / phase 4 — optimize and dogfood

- Tune for the existing AMD64 fleet baseline and modern Zen (Zen 5 on
  Threadripper), retaining a portable baseline path. Profile register
  pressure, flags, SIMD/crypto, atomics, block chaining and syscall costs
  before tuning. Measure single-thread and concurrent test throughput on
  a quiet or reserved host, with paired trials and recorded resource use.
- Primary metric is native-ARM64-equivalent successful tests per CPU-hour,
  not raw passes or speed on incomplete suites. Record native baseline
  failures, unsupported features, test coverage, p50/p95 startup,
  wall time, RSS and scaling. No missing tests count as faster execution.
- Production replacement of QEMU-user requires correctness on the
  supported corpus and at least 2x its useful throughput on a matched
  benchmark; the gate is not a veto on R&D. Roll out explicit development
  execution via existing fleet/CI tooling with QEMU as an opt-in separate
  baseline, never silent fallback. Native ARM64 remains authoritative for
  release, weak-memory and architectural performance qualification.

## Targets (proposed, not measured)

The owner's targets. None has been measured on this fork yet; each column
pair is a first target and a stretch target.

| Workload | First | Stretch |
|---|---|---|
| XSH process startup | 10 ms | 3 ms or less |
| XSH suite throughput vs QEMU | 3x | 15x |
| SQLite vs QEMU | 2x | 4x |
| zstd vs QEMU | 1.5x | 3x |
| Crabc test suite | full parity with native | 5x QEMU |
| Translation-cache hit | under 5 ms | under 1 ms |

## Non-goals

See the [charter](charter.md): no system mode, no binfmt registration, no
substitute for native release qualification.
