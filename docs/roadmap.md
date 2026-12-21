# Roadmap

Owner direction, 2026-12-21: stop investing in RAX and pursue a specialized,
Rust-first derivative of arm64emu-user, forked as a Tier 2 research project
rather than designated a production translator. Evidence for the decision is
the S0/S1 shootout in Stuff,
[docs/arm64-emulation.md](https://github.com/laputa-systems/stuff/blob/main/docs/arm64-emulation.md).

Primary metric: **successful arm64 tests per CPU-hour** on the fleet corpus.
A test counts only when its result matches native arm64.

## Status

Phase 1 is in progress.

- CI no longer runs `make test32-jit`. At the fork point the `sigtramp`
  fixture hangs under the i686 JIT backend until the job's 180-minute limit;
  upstream's own run on 90fe88c was cancelled the same way. Next step:
  reproduce it in an i386 container, then fix the backend or delete it with
  the other 32-bit host support in phase 4.

## Sequence

1. **Repair the C reference; establish correctness and reproducible benchmarks.**
   - Root-cause and fix what stops the fleet suites (the `xsht test` crash,
     the Crabc failures, `fchmodat`/`fchmodat2` semantics), each behind a
     regression test that fails first.
   - Make every unsupported syscall or feature fail explicitly and visibly; no
     silent fallback, and no fallback to QEMU in qualification runs.
   - Native arm64 references: CI on `ubuntu-24.04-arm` runs the pinned corpus
     natively; x86_64 CI runs the same corpus under `arm64chroot`.
   - Instrument startup finely (loader and mapping, translation, syscalls,
     dispatch) so cost is not attributed wholesale to translation.
   - Re-measure with CPU time, interleaved rounds and recorded host load.
2. **Extract boundaries**: decoder, guest state, memory, syscall personality,
   interpreter, JIT. Each boundary gets an interface the differential tests
   can drive on its own.
3. **Incremental Rust port**, differential-tested against the pinned C
   reference at every step. The C reference stays buildable until the last
   boundary is replaced.
4. **Specialize for fleet platforms**: static musl aarch64 guests on x86_64
   Linux hosts. Remove what no fleet workload needs once measurement shows it
   costs something.
5. **Optimize beyond the reference**: Zen 5 code generation, startup latency,
   persistent translation caching, and aggregate CI throughput.

## Research objectives

- **Persistent translation caching is a core objective**, not an
  optimization detail. Short processes dominate the fleet suites (an XSH test
  spawns several), and every process today translates from cold. A cache keyed
  by guest code identity must be measured for hit latency, invalidation
  correctness and disk cost.
- **Forge is redirected to lowering arm64emu-user's linear IR.** The
  hand-written AMD64 backend stays. A Forge backend must earn its place by
  measurement (compile latency per block and generated-code quality against
  the existing backend) before it replaces anything.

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
