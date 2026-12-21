# arm64emu-user charter

Fleet work follows the [Fleet Creed](https://github.com/laputa-systems/stuff/blob/main/docs/charter.md):
**Own the stack. Kill needless machinery. Prove it where it runs.**

This repository is the laputa-systems fork of
[sylirre/arm64emu-user](https://github.com/sylirre/arm64emu-user), forked at
`90fe88ca71794d29eecddc4b8925d68b79a2c342` as a Tier 2 research project. It is
not a production translator.

## What it owns

A specialized AArch64-on-x86_64 Linux userspace translator for fleet CI. Its
job is to run the fleet's static aarch64 musl test binaries (XSH, Crabc,
BusyBox, SQLite, zstd, and the corpus that grows from them) on x86_64 Linux
hosts, faster and more cheaply than `qemu-aarch64`, with results that match
native arm64.

## What it won't become

- **A general or console emulator.** No system mode, no other guest ISAs, no
  desktop or interactive-terminal product. Android/Termux, Bionic, proot
  workarounds and non-AMD64 host backends are out of scope and will be
  retired from the production path before the Rust port. The pinned C
  reference preserves their history, not a second maintained product.
- **A binfmt handler.** Fleet Linux hosts never register binfmt_misc handlers.
  The translator is always named on the command line
  ([policy](https://github.com/laputa-systems/stuff/blob/main/docs/fleet.md#emulation-on-linux-hosts)).
- **A release-qualification substitute.** Release builds and arm64
  qualification stay native. Results under translation are development
  evidence only.

## Architecture direction

Own the CPU translator, not a second Linux kernel. Reuse the donor's
instruction semantics, decoder, interpreter, linear IR and AMD64 JIT.
Prefer native kernel filesystem, mount, permission and process semantics
where a bounded experiment proves equivalence; retain the necessary
AArch64 ABI translation. Use a real kernel-backed isolation boundary,
not the emulator's virtual rootfs as a security guarantee. Specialize
before porting retained components to Rust. Keep a buildable C reference;
reject architecture changes that weaken correctness or isolation.

## How it serves the stack

- Measured by **successful arm64 tests per CPU-hour** on the fleet's real suites,
  not by synthetic benchmarks.
- Every unsupported syscall or feature fails explicitly and visibly. In
  qualification runs nothing falls back silently, neither inside the
  translator nor to QEMU.
- Correctness is defended by differential tests: native arm64 hardware first,
  the pinned C reference second, QEMU only as a secondary oracle.
- The C reference stays buildable and pinned while a Rust port replaces it a
  boundary at a time ([roadmap](roadmap.md)).
