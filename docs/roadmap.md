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

### Current C reference for the Rust port

The Rust port uses `77ef04cf54c7fbb96b646e5e6d25f591567de3b0`
for its C reference. From a clean checkout at that commit, run
`make arm64chroot` with the Makefile defaults (`cc`, `-O2`, gnu11).
The exact commit passed [CI](https://github.com/laputa-systems/arm64emu-user/actions/runs/51874043843)
and the [corpus](https://github.com/laputa-systems/arm64emu-user/actions/runs/51874043818).
The corpus run compared native Arm with x86-64 JIT using the pinned inputs
in `bench/corpus/pins.sh`: all Crabc tests and every tenth XSH test. It is
not a full XSH corpus run; the earlier full-run limits below still apply.
The historical tag below remains available, but is not the Rust port pin.

### Frozen C reference

The annotated tag `reference/c-2026-12-21` pins
`39af3f9fc7f13c279e94d11d8c80b43dfa96dab2`, the repaired C reference that
later work is measured against. Build it from a clean checkout of the tag with
`make arm64chroot`; the Makefile's defaults (`cc`, `-O2`, gnu11) are the
whole recipe. CI builds it with Ubuntu 24.04's gcc. The throughput pairs below
used Alpine 3.25's gcc 15.2.0, linked dynamically against musl. The corpus
inputs are pinned in `bench/corpus/pins.sh`.

The closeout merged #7 to #16 and #18 to #21: `openat2` with the
`RESOLVE_*` flags, `PR_SET_PTRACER`, `capset`, `prlimit` on another
process, `/proc/<pid>/task/<tid>/syscall`, other processes' `SigIgn` and
`SigCgt`, `ioprio_get`/`ioprio_set`, statx mount IDs, trailing-slash names,
thread state across exec, and three ptrace races (#15, #16, #19).

#### Correctness against native arm64

The corpus workflow runs the pinned corpus natively on `ubuntu-24.04-arm` and
under `arm64chroot -j` on x86_64, in one environment: the same binaries, the
same Alpine rootfs with the tools the tests need, the same test ids, identity,
limits, signals and variables. A probe checks that on every run, and the six
facts that may differ are declared with a reason
([corpus comparison](corpus.md)). The comparison fails on a difference in
either direction. Run 51331739067 (`81613ce`):

| Suite | native arm64 | arm64chroot `-j` | Differ | Differ before equalization |
|---|---|---|---|---|
| Crabc | 778 ok, 3 failed, 5 ignored | 778 ok, 3 failed, 5 ignored | 0 | 7 |
| XSH, every tenth test | 1,753 ok, 9 failed, 32 skipped | 1,742 ok, 16 failed, 36 skipped | 11 | 51 |

The last column is run 51280569248 on `main`, counted by the same comparison.
The old gate read only native passes, so it reported neither the 14 XSH
differences where native arm64 did not pass nor two native Crabc failures
that passed under emulation. More than
120 XSH tests failed on both sides, and counted as equal, only because `xsh`
was not on the tests' `PATH`.

The remaining differences:

| Cause | Tests |
|---|---|
| namespaces, which are not created (known limitations); the tests skip | 7 XSH |
| Landlock unsupported by design | 1 XSH |
| time limits on the 4-vCPU runner, listed as flaky: `uu-ln`, `seq` | 2 XSH |
| `uu-sleep`: a signal sent as the process started was lost; fixed since (`tests/fixtures/earlysig.c`) | 1 XSH |

The nine XSH and three Crabc tests that fail on both sides are workload
failures: the pinned XSH release has no `xsh-test-helper` and no
`native-tests` feature, some account fixtures and a util-linux version string
do not match the rootfs, and the three Crabc tests need root or
`CAP_SETGID`.

##### The full corpus

Run 51759575622 (`06acf67`, XSH `5490e60`) ran every test, not a sample:

| Suite | native arm64 | arm64chroot `-j` |
|---|---|---|
| XSH, 18,884 tests | 18,510 ok, 114 failed, 260 skipped | 18,387 ok, 127 failed, 2 timed out, 368 skipped |
| Crabc, 786 tests | 778 ok, 3 failed, 5 ignored | 778 ok, 3 failed, 5 ignored |

Every difference has a cause in `bench/corpus/baseline-full.txt`, and a full run
now passes or fails on it ([corpus comparison](corpus.md)). One is a time limit
that the emulator never meets: `test_gate_prepares_each_cargo_harness_once_...`
allows 120 s and takes 3m46s. The other 116:

| Cause | Tests |
|---|---|
| namespaces, which are not created (known limitations); the tests skip | 98 |
| Landlock, unsupported by design; the tests skip | 8 |
| `mountpoint --show` needs `statmount`, which the advertised 6.1 kernel lacks | 3 |
| no pid 1, because a guest sees only guest processes | 2 |
| the guest's own empty kernel log; the first process has no parent; a native test that another one's leftover user fails | 1 each |
| `/proc/self/exe` of a removed program; `ss` on unix sockets | 1 each |

Another 20 tests are listed as flaky, because the runner's speed decides them.
Most start one applet, which the emulator compiles from nothing in a few seconds
on a hosted runner, against a limit of 1 to 5 seconds. None of them hangs: each
passed on a faster host, in another run or with its limit raised.

The list had 69 entries when the emulated side ran a test on every CPU, and each
full run found three to five more. With one test for every two CPUs a shard takes
47 to 78 minutes, where it took 40 to 71. A full run missed 27 to 55 limits
before and 8 to 17 after, and the first six of those runs missed none that
had not been listed before. The 49 entries that all six met went. Run
51675296629 (`5d684b9`) is the first green full run. Two of the 49 missed their
limits again in run 51759575622 and are back: `tr` of the 12 GB that
`test_gnu_od_big_w_log` writes, and the one second that the round-robin `split`
test gives the applet.

One test at a time on each 4-CPU shard is still being measured: run 51800289529
of branch `ci/corpus-quarter-jobs` is the first of the two full runs it needs.
Until both are compared, the number of jobs stays at half.

Run 51486787109, on the merge of the previous round of fixes, had 84 tests that
failed or timed out where native passes. 54 of them are such speed limits and 10
are the environment. 20 were emulator defects, of which 14 are fixed. The fixes:

| Fixed | Fixture |
|---|---|
| a syscall that `strace` cancels to inject an error | `tests/ptrace/cancelcall.c` |
| `VmHWM` kept the peak of the image before an `execve` | `exechwm` |
| a fault signal sent to a process whose main thread blocks it, or while it makes a thread | `syncsigshared`, `startsig` |
| `no_new_privs` shared by all threads of a process, found by a new XSH test after that run | `nnpthread` |
| `ioctl` on a closed descriptor, `BLKRRPART`, `FITRIM`, `SIOCETHTOOL` | `ioctldev` |
| reads of `/proc/self/mem` | `procmem` |
| the mount and file system type of a descriptor or a bind | `mntfd` |
| the name of a unix socket bound to a path | `unixname` |
| close-on-exec descriptors stayed open while the new image loaded | `execcloexec` |
| lookups below a directory whose path is longer than `PATH_MAX`, five tests, after that run | `deeppath`, `deepcontain` |

One more fix, for `F_DUPFD` on a closed descriptor (`fcntlcmd`), lets a test run
that skipped. The emulated run also binds the host's `/dev` now, as the native
run does, which fixed five tests.

The syslog flood that seemed to need 2.1 GB was the `VmHWM` defect: the figure
was the peak of the program before the `execve`. The test now gets as far as its
rate limit, which a hosted runner is too slow to reach, so it is listed as flaky.

Left open:

- **`/proc/self/exe`** is the path the program was opened by. Once that file is
  removed or replaced, a kernel still opens the running image and the emulator
  does not. It would have to hold the image open, and a descriptor of its own
  would show in the guest's table, whose numbers are the host's.
- **`ss` on unix sockets** reads `NETLINK_SOCK_DIAG`, whose replies pass through
  with the host's name for a socket. The names have to be rewritten in each reply,
  which changes its length, on every receive path.

What counts as a defect here: a wrong result, a crash or growth without a bound,
and anything that a fleet job needs. A skip because of a refused namespace or
Landlock is intended ([known limitations](#known-limitations)).

#### Throughput

The XSH sample (every tenth of the 1,794 test ids, the `sync` tests
excluded) ran four times in ABBA order with `xsht test --jobs 2 --timeout
600s`. Each run was pinned to CPUs 24 to 31 of the 32-core x86_64 host inside a
10 GiB bench admission cgroup, at load1 2.8 to 9.1. Both runners executed the
same aarch64 `xsh` and `xsht` binaries. arm64chroot `-j` ran them in the
minimal Alpine corpus rootfs. qemu-aarch64 11.1.4 (user mode, no binfmt) ran
them on the host, with the host's tools.

Tests per CPU-hour count user plus system time of the whole run. The useful
column counts only the 1,680 ids that passed in all four runs.

| Run | Runner | Passed | CPU s | Wall s | Peak RSS | Tests per CPU-hour | Useful per CPU-hour |
|---|---|---|---|---|---|---|---|
| 1 | arm64chroot `-j` | 1,705 | 3,084 | 1,364 | 3.1 GB | 1,990 | 1,961 |
| 2 | qemu-aarch64 | 1,721 | 6,589 | 3,189 | 2.4 GB | 940 | 918 |
| 3 | qemu-aarch64 | 1,722 | 6,598 | 3,149 | 2.4 GB | 940 | 917 |
| 4 | arm64chroot `-j` | 1,704 | 3,358 | 1,477 | 3.8 GB | 1,827 | 1,801 |

arm64chroot delivers **2.05 times qemu's useful throughput** (1,881 against
918 per CPU-hour, the means of the two runs each) and 2.03 times its raw
throughput. Run 4 started at load1 9.1 while another tenant was busy and spent
9% more CPU than run 1. Peak RSS is the run's `ru_maxrss`. These pairs
supersede the provisional single pair (1,915 against 952).

The pass gap: 41 ids passed under both qemu runs and under neither arm64chroot
run. Every one is a rootfs gap of the emulated environment, not an emulator
defect:

| Cause | Tests |
|---|---|
| `git` missing from the rootfs | 13 |
| util-linux reference executables missing | 12 |
| `perl` missing | 5 |
| `bash`, `script`, `zip` or `filefrag` missing | 4 |
| `strace` missing | 2 |
| empty `/sys`, no tzdata, `/etc/group` gids, invoking identity | 1 each |
| a cargo-steps test whose plan follows the checkout it runs in (the qemu run uses the x86_64 checkout) | 1 |

The six emulator defects that the provisional pair found are fixed (#9, #10,
#12, #20). 23 ids pass under both arm64chroot runs and neither qemu run
(qemu-user defects and environment). One id differed between the two
arm64chroot runs and one between the two qemu runs.

#### Known limitations

These stay open in the reference. Each is evaluated against the kernel-backed
personality rather than repaired in the legacy one.

- **Landlock.** `landlock_create_ruleset` is in the designed-ENOSYS set, so
  `--strict` stops `xsht` itself when `tests/xsh/stdlib/linux_confined.xsh`
  probes for Landlock. Natively those tests pass; under the emulator they skip.
  XSH corpus runs therefore stay non-strict (#22, draft).
- **Namespaces are not created.** `unshare`, `clone` and `setns` answer `EPERM`,
  but for a mount namespace as fake root ([syscalls](syscalls.md)). Seven XSH
  tests that build one natively skip (`dhcp-integration`, `dhcp-world`,
  `ethtool`, `ifconfig`, `lsns`, `net-state`, `unshare`). Real namespaces belong
  to the kernel-backed personality.
- **`SIOCSIFADDR` and `SIOCSIFNETMASK`** are unsupported. Translating them is
  not enough for the `ifconfig` test that sets addresses, which first creates a
  dummy link in a namespace of its own; and without one the translated call would
  change the host's interface.
- **A native Crabc test can hang.** `signal_process` hung on arm64 in 3 of the
  15 native results checked, among them run 51304162700 and attempt 1 of run
  51373923076. Its child asserts that no signal is
  pending after it has told the parent to send one; if the signal arrives first,
  the child dies and the parent waits on a pipe it holds open itself. That
  reading comes from the source at `4162c56`; the hung child was not captured.
  The comparison reports it as a changed native result, which fails the gate;
  rerun the failed jobs once. The fix is merged in crabc-rs
  (https://github.com/joshuarli/crabc/pull/69), and the corpus pin still
  predates it.
- **`tests/ptrace/attachwait.c` and `ignoredwait.c` assume a pre-7.3
  kernel.** On Linux 7.3 a `sigtimedwait` interrupted by a ptrace stop is
  restarted, and it returns EAGAIN when its timeout expires instead of EINTR.
  Both tests fail natively on Linux 7.3.7 (M1 Max, Docker): `attachwait`
  prints `FAIL: t: the wait answered x` after waiting 20 s. They also fail
  under the emulator on a 7.3 host. CI kernels (7.0) still pass them.
- **A native XSH test failed half the time** on the previous pin, and with it the
  full run: `test_gnu_dd_bytes_log` runs `dd` with a 256 KiB stack. XSH fixed it
  in `1565e0778`, which the current pin has, and the test passed natively in both
  full runs since (51721801071 and 51759575622).
  `test_a_real_syscall_trace_counts_its_helpers` timed out natively once (run
  51670298535), where it takes about 30 ms.
- **`PTRACE_TRACEME` after the parent has died** answers `EPERM`, where a kernel
  makes the new parent the tracer. `test_gnu_cat_splice_log` shows it now and
  then: `timeout .1` ends `strace` during its start-up probe, whose child then
  prints the error. Nobody would collect the stops of such a child, so this
  stays as it is.
- **Flakes:** `shared-proc: cross-invocation cmdline via broker` once (run
  50790274568), and `ptsioctl (denied tier)` twice, in the clang job (run
  50815431914) and the gcc interpreter job (run 51687660871), where the line for
  the orphaned process was missing.
- **The full corpus is not a standing gate.** It runs by hand against its own
  baseline (see "The full corpus" above), and its compare step has passed once on
  a hosted runner (run 51675296629, on the previous XSH pin); CI holds every tenth XSH test to native.

### Phase 1 measurements

The sections below record phase 1 as first measured, before the closeout.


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
| openat2 | 4 | Not implemented. | Fixed (#7). |
| `/proc/<pid>/task/<tid>/syscall` | 3 | The file reads EACCES, so a test cannot see a sibling blocked in a syscall. | Fixed (#13). |
| signalfd and guest RT signals 63/64 | 2, plus a hang | Host 62–64 were the emulator's own, so the guest's were held where signalfd and the pending set do not look. | Fixed: the emulator uses host 32 and 33 instead (`tests/fixtures/sigtop.c`). |
| prlimit on a child | 1 | RLIMIT_NOFILE is virtualized per process, so another process's limit is unreachable and the call returns EPERM. | Fixed (#14). |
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
`prctl(PR_SET_PTRACER)` (`0x59616d61`). Both are implemented now (#7, #8).
XSH still runs without `--strict`; see Landlock under the known
limitations.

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
  the two, first their environments and then their results in both
  directions. Its first JIT run (50745844406) found:

  | Suite | native arm64 | arm64chroot `-j` | Pass natively, not emulated |
  |---|---|---|---|
  | Crabc | 773 ok, 7 failed | 759 ok, 12 failed | 15 |
  | XSH, every tenth test | 1,599 ok, 156 failed, 39 skipped | 1,464 ok, 277 failed, 53 skipped | 123 |

  Of the 123 XSH tests, 79 fail with ENOSYS from `openat2` and 23 need a
  tool the minimal rootfs lacks; 21 need triage. The 15 Crabc tests are the
  classes listed above. The only features reported unsupported were
  `openat2` and `prctl(PR_SET_PTRACER)`.
- The 32-bit host builds are retired. At the fork point the `sigtramp`
  fixture, which floods a thread with 20,000 signals, took 34 minutes under
  the i686 interpreter and did not finish in 107 minutes under the i686 JIT,
  so the job hit its 180-minute limit; upstream's own run on 90fe88c was
  cancelled the same way. The i686 and ARM32 backends, `make m32`, `make
  test32` and `make test32-jit` are gone; the tagged reference keeps them.
- On GitHub's runners (kernel 7.0) every emulator process that lives past
  about 50 ms gains 8 to 9 MB of RSS: pages 0 to 2047 of the shared process
  registry mapping become resident whatever the guest does. It does not
  happen on Linux 7.3 hosts, and transparent huge pages are off for shmem
  there. The `vachurn` fixture now waits past it in both runs. Next step:
  find what touches those pages, since it inflates every short-lived guest
  process on those kernels.

### Generated instruction tests and a donor reading, 2026-12-23

Instructions generated from Arm's A64 specification by TinyARM's `isa-diff`
(Apache-2.0, https://trylle.com/xlab/tinyarm, `65d5bdf`) ran on Neoverse N2
(`ubuntu-24.04-arm`) and under the three engines: 1.15 million
single-instruction cases and 200,000 short streams. They found defects that
the suite missed.

- **Fixed, each with a regression test:** a guest could kill its emulator
  with a misaligned STXP; misaligned exclusives and ordered accesses did not
  fault; atomics reported the wrong signal code; FPCR.RMode was ignored by
  arithmetic; scalar SQSHL raised SIGILL at b, h and s; three NaN rules, two
  flush-to-zero corners and FPCR/FPSR reserved bits were wrong. In the JIT,
  `.2s` arithmetic leaked flags from unused lanes, a faulting access lost
  NZCV from the signal frame, and a fetch fault reported a stale pc.
- **Adopted:** `insnfuzz wide` reaches these classes with no new dependency.
  Without the fixes it fails in all three engines.
- **Rejected:** vendoring the Python tools, and a scheduled job that fetches
  the specification. Arm's notice limits its reproduction, so neither it nor
  anything derived from it is in this repository.
- **Fixed later, from the same list:** SP alignment checks
  (`tests/fixtures/spalign.c`), address tags in `si_addr` and in branch targets
  (`tagaddr.c`), and x0 after `SECCOMP_RET_TRAP` (`seccomp_x0.c`). The kernel
  reports the tag only to a handler with `SA_EXPOSE_TAGBITS`; the emulator
  reported it to every one.
- **Open, outside the CPU core or larger:** many unallocated words
  still execute; FPCR.DN and FPCR.AHP are not modelled; SSE misses Underflow in
  a sliver below the smallest normal. FEAT_MOPS was not checked, because the
  runner lacks it.
- **Trap for the next sweep:** a harness that rewrites one code page tests the
  interpreter under `--jit`, because translation stops after 32 invalidations
  of a page (`JIT_THRASH_LIMIT`). Raise the limit in a scratch build or
  spread the cases over pages, as `insnfuzz` does.
- **Donor unchanged.** The question was whether TinyARM's x86-64 translator is
  at least 1.5 times faster than `arm64chroot -j`. It is not. Over 20 paired
  runs of the pinned XSH release on a Ryzen 9 9950X (load 22 to 39, two pinned
  CPUs), the median CPU ratio of ours to TinyARM's, guest boot (0.2 s)
  excluded, was 0.98 (range 0.73 to 1.29) for an arithmetic loop and 1.06
  (0.62 to 2.09) for 100 XSH startups in one guest. With a warm `A64_PCACHE`
  the startups took 0.83 times TinyARM's CPU (0.48 to 1.71). The host was busy,
  so only the large ratio in question is decided. In an earlier six-round run
  `qemu-aarch64` 8.2.2 matched both on the loop and took over twice our CPU for
  the startups.

To reproduce the sweep, generate cases with `tools/isa-diff` at that revision
from the archive its README pins, build its `hwrun.c` statically, run the same
case file on an arm64 host and as `arm64chroot / hwrun CASES OUT WORKERS`, and
compare with its `compare.py`. For the reading, build TinyARM with Zig 0.17.0
and its Linux 7.4 configuration, and time a static launcher that forks and
executes XSH, as the guest's init and under each user-mode emulator.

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
- Done: the native and emulated corpus environments are equal (same ELF bytes,
  rootfs tools, test selection and resources, with declared kernel
  differences), and every difference between the results is reported by kind
  and listed with a cause.
- Done: the full XSH functional corpus ran, its gaps are classified under "The
  full corpus" above, and it has a baseline of its own. Repeat it on the pinned
  reference. Native ARM64 release qualification stays separate.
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
- **Kernel-paths status (#31, draft, 2026-12-21).** `--kernel-paths`, in
  its own user and mount namespace or inside bwrap, matches the legacy
  resolver on all 282 fixtures and the XSH and Crabc corpus. The only
  differences come from the single-id map. The chosen direction is
  kernel-only paths, gated on correctness parity, in five steps; #31 has
  them. Step 1, id parity, stopped at its stop condition. An unprivileged
  subordinate id map is possible in CI but not on threadripper as
  configured. Even a full map leaves real root and the caller's
  supplementary groups unmapped, so host-root-owned files outside /proc
  read as 65534. Kernel-only paths wait on an owner decision: either
  approve the threadripper subid setup and accept that residual, or keep
  the legacy resolver.
- In parallel, assess direct/reserved guest address mapping versus the
  existing soft MMU/D-TLB. Keep the reference memory path until the
  experiment proves guest address-space, protection, mapping, fault,
  shared-memory and code-invalidation semantics. Measure memory-intensive
  kernels, startup, RSS and guest page-size behavior. Reject a fast path
  with weaker correctness or isolation.
  Measured 2026-12-21 (#33): the probe costs 5–11% of XSH user cycles and
  under 4% on Crabc. That is no-go until translation cost falls; then
  re-measure with `A64_JIT_PROBE_DUP`. A fixed-offset mapping with a 45-bit
  guest window fits beside the emulator; a full 47- or 48-bit guest needs
  LA57. #33 stays a draft branch to keep the measurement hooks.

### P1 / phase 3 — extract and incrementally port the retained core

- `make arm64chroot-rust` builds an experimental binary using Rust mask
  decoding in the interpreter and predecoder, and Rust instruction decoding
  and arithmetic for interpreted add/sub immediate instructions. Set
  `RUST_PROFILE=release` for optimized Rust. The default C binary and the
  JIT arithmetic emitter remain unchanged. `sh tests/rust-core.sh` compares
  all 16,384 mask encodings, 16,868 arithmetic cases and 512 add/sub immediate
  cases with the C helper.
  `sh tests/rust-integration-linux.sh` compares a guest instruction fixture with
  QEMU and C in interpreter, predecode and JIT modes. The Rust library and
  bridge also build with Forge v0.2.1, nightly-2026-11-09 and
  `--no-llvm-fallback`. With the pinned corpus inputs from run 51874043818,
  the C, Cargo-built and Forge-built binaries each produced the same results
  for all 786 Crabc tests: 778 passed, three failed and five ignored. Each
  ran the 252 binaries with the corpus runner in JIT mode. This is a C-to-Rust
  comparison on one x86-64 host, not a fresh native Arm comparison; XSH corpus,
  native instruction qualification and performance measurements remain
  pending. See [corpus comparison](corpus.md) for the runner and pinned inputs.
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
- **Translation cost.** Emulator C, mostly translation, takes 73% of Crabc
  and 44% of XSH user cycles under `-j`. #32 removed a store-forwarding
  stall in the emitter, leaving the emitted code identical. It saved 16.8%
  of Crabc user cycles and 7–16% on XSH.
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
  at most the 14% spent in the frontend. On the XSH stride sample (every tenth
  test, 1,794 ids, two jobs, CPUs 24 to 31, ABBA runs) a warm cache runs the
  same 1,566 passes, 177 failures and 51 skips in 0.71 times the CPU time and
  0.77 times the wall time of `--jit` alone: about 2,160 against 1,540 passed
  tests per CPU-hour. The cache is bounded (`A64_PCACHE_MAX_BYTES`) and gated
  by `tests/run_pcache.sh` in `make test-jit`. Still open: code outside the
  program image, and the `xsht` runner itself, which translates 89.6 million
  blocks for 185 thousand distinct ones (repeated code-cache flushes; raising
  `JIT_MAX_BLOCKS` alone does not change it, so part of the speedup is not
  startup).

#### Forge as a second tier, 2026-12-23

**Verdict: stop with Forge as the backend; keep the trace tier as an idea.** The
rule had two parts, both on top of `A64_PCACHE`, the only setting in which
processes could share compiled regions. A second tier must cut total user cycles
by at least 15% on one real workload, compile cost included: it does, narrowly
(-17.6%, or -16.2% after correcting for the control). Forge itself must be needed
for that: this is not shown. Most of the gain is there without its optimizer, and
the alternative, a small allocator for traces, was not built.

The prototype is `research/forge-dbt` with two compile-time defines,
`A64_TIERPROF` and `A64_TIER2`; the shipped emulator is unchanged. It joins hot
blocks into a trace (at most 16 blocks or 128 instructions, loops back to the
head only), keeps guest registers and flags in SSA values across it, shares
D-TLB probes and lowers the result to one Forge function. A miss or fault leaves
the region at the start of that instruction and interprets it. Forge ed91e31
needed no change.

*Correctness, measured.* 2,493 regions from Crabc, 100 random states each,
showed no difference from the interpreter in registers, flags, memory, PC or
fault position at any of five optimization levels (249,300 runs a level, 141,700
of them ending in a fault). The 300 hottest, as traces and as single blocks, also
ran 2,000 states each with none (1.2 million runs). The existing emitter,
checked the same way on single blocks, showed none either.

*Coverage, measured.* All but about 0.4% of the guest instructions executed in
the XSH and Crabc profiles are in the lowered subset. The rest (atomics, helper
calls, `ADC`/`SBC`, most vector and floating-point operations) end a region.

*Compile cost and code, measured on the Crabc regions.*

| | Compile | Host bytes per guest instruction |
| --- | --- | --- |
| Existing emitter, per block | 0.7 to 1.6 us | 112 to 117 |
| Forge, no optimizer, fast codegen, per trace of 30 instructions | 83 us | 68 to 73 |
| Forge, chosen pass list, per trace | 274 us | 68 to 73 |
| Forge `-O2`, per trace | 417 us | 68 to 73 |

On single Crabc blocks, weighted by entries, Forge's code runs 26 to 29% fewer
instructions than the emitter's. Paying for a block's compile takes about 30,000
entries with the fast mode and 146,000 with the pass list; cycles in that run
were noisy.

*XSH test files with `A64_PCACHE` on both sides, measured; the deciding run.* The
299 ids in 8 chunks, baseline and candidate at the same time, 48,962 regions
compiled beforehand and one cache directory per side (bounded at 8 GiB):

| | Cycles | With compile cost |
| --- | --- | --- |
| Caches warm | -20.2% (chunks -17.1% to -21.5%), 3,758 to 2,999 G | **-17.6%** |
| Caches being filled | -16.6% (chunks +10.4% to -22.8%) | -14.1% |

Compile cost is 96.4 G user cycles, measured in a separate run that formed and
compiled every region, and charged once to one run of the 299 ids. Three warm
control pairs of identical builds put the candidate's side 1.8% lower (0.7% to
2.9%), a bias in its favour: correcting for it leaves -16.2%, or -15.2% at the
worst pair. Pass, fail and skip counts were the same on both sides in all 16
pairs.

*XSH test files without the cache, measured.* User mode, the same regions,
**compile time not in these figures**. Baseline and candidate ran at the same
time; pairs of identical builds differed by a median 0.3% (-1.8% to +1.0%). Both
sides had the same pass, fail and skip counts.

| Sample | Cycles | Instructions |
| --- | --- | --- |
| 299 ids in 8 chunks, the ids that were profiled | -21.1% (chunks -15.9% to -23.7%) | -36.1% |
| 74 ids that were not profiled | -22.4% | -37.5% |

*Other settings net of compile time, estimated* from compile time per
instruction and profile counts at 4.5 GHz, not run:

- Regions compiled in every process: about -8%, or -9% with the fast mode. This
  fails the rule.
- Crabc: generated code is 20.4% of its user cycles, so 15% is practically out
  of reach.

*Where the gain comes from.* On a 37-id sample (instructions, unpaired runs)
16,384 traces saved 33.5% with the pass list, 33.6% with `-O2` and 30.8% with no
optimizer; the same number of single blocks saved 16.0%. Traces and the state kept
across them matter most; Forge's optimizer adds about 3 points.

*What a tier without Forge would have to own.* Trace selection, lazy flags,
probe sharing, exits and invalidation are the same work either way: about 1,300
lines of the prototype (`region.rs`, `lower.rs`), none of it from Forge. Without
Forge the emulator would also need:

- a register allocator that works across blocks, loops and exits, with spills
  and parallel moves at joins. The current emitter maps registers within one
  block and has none of this;
- instruction selection and an encoder that take allocated registers, including
  addressing modes, compare-and-branch fusion and the vector subset;
- short and long branch layout, and relocations for its exits;
- value numbering and dead-code removal, if it wants the last 3 points.

Forge supplies all four, tested by its own suite, for 83 us or more per trace
and a Rust dependency. It has no pinned registers or custom calling convention,
so each region entry pays moves and callee-saved pushes, and each exit one more
jump. A small register allocator across blocks in the current emitter might give
most of the gain without Forge. That is an untested idea and is not scheduled.

*Tooling, on the branch `research/forge-dbt` only.* The block profile is the
`A64_TIERPROF` code in `src/jit/jit.c`, read by
`research/forge-dbt/src/profile.rs`. The differential check is `src/check.rs`
there, with `src/emu.rs` and `shim.c` around the emulator.

*Not measured:* the counters a real first tier needs to find hot blocks, which
would come out of a margin of 1 to 3 points, Forge's fast mode with the cache on,
invalidation of a region through any page but its first block's, signals and
self-modifying code inside a region, bus-fault fixups, floating point and arm64
hosts.

To reproduce: run an emulator built with `-DA64_TIERPROF` and
`A64_TIERPROF=DIR`; then `forge-dbt check DIR 2500 traces trace 100`,
`forge-dbt cost DIR 2500 traces`, `forge-dbt plan DIR` and
`forge-dbt build DIR 49152 traces trace FILE`; then run one built with
`-DA64_TIER2` and `A64_TIER2=FILE`, and without the variable for the baseline.
For the deciding run set `A64_PCACHE` to a separate directory per side, outside
every writable bind; inside one the emulator turns the cache off.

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
