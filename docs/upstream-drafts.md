# Upstream report drafts

Drafts of reports for sylirre/arm64emu-user. Each needs the owner's consent
before it is posted, and upstream has GitHub issues disabled, so the route
(pull request, mail) is also the owner's call. All are pinned to
`sylirre/arm64emu-user@90fe88ca71794d29eecddc4b8925d68b79a2c342`, which was still the upstream tip on
2026-12-21.

Each draft was observed on this fork: the regression test named in it fails on
that commit and passes on the fork's fix. The two inline programs below were
run as shown against both builds. Before filing a draft, still:

1. Rebuild the reproduction as one self-contained Dockerfile: the base image
   pinned by digest, the source fetched by full commit, and the test program
   inlined. Then run it with `docker build --no-cache` against the base
   and the fix.
2. Re-check that the upstream tip still fails, and look for duplicates.

The fork's test harness builds the guest programs as static aarch64 musl
binaries (clang `--target=aarch64-alpine-linux-musl` with an Alpine aarch64
sysroot) and runs them as `arm64chroot ROOTFS ./prog` with an Alpine
aarch64 minirootfs.

## fix(proc): guest threads overflow musl's default host thread stack

**Summary.** `sys_clone` creates each guest thread's host pthread with an
attribute that sets no stack size (src/sys_proc.c:1980-1987), so the thread gets the host libc's
default stack. glibc sizes that stack from RLIMIT_STACK (8 MiB). musl gives
128 KiB, and the deepest syscall handler needs more than that: `sys_openat`
holds about 78 KiB of locals and `path_walk` about 41 KiB. An
arm64chroot built against musl dies with SIGSEGV the first time a second
guest thread opens a file. Rust's test harness runs every test on its own
thread, so this crashes most Rust test binaries.

**Environment.** arm64chroot built with the host toolchain on Alpine x86_64
(musl 1.2.6, Linux 7.3.9); the guest is a static aarch64 musl binary.

**Reproduction.** The guest program opens a file eight directories deep from
a second thread. The fork's `tests/c/threadstack.c` also renames, stats and
unlinks it.

```c
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

static void *worker(void *arg) {
    (void)arg;
    int fd = open("/tmp/d/1/2/3/4/5/6/7/8/f", O_CREAT | O_WRONLY, 0644);
    printf("open: %s\n", fd >= 0 ? "ok" : "failed");
    return NULL;
}

int main(void) {
    system("mkdir -p /tmp/d/1/2/3/4/5/6/7/8");
    pthread_t th;
    pthread_create(&th, NULL, worker, NULL);
    pthread_join(th, NULL);
    puts("done");
    return 0;
}
```

On the base, arm64chroot exits with SIGSEGV (status 139) and prints nothing. With the fix
it prints `open: ok` and `done`.

**Fix.** Set an explicit 8 MiB stack (`pthread_attr_setstacksize`) on
the guest-thread attribute, matching what glibc gives by default
(laputa-systems/arm64emu-user@e00dbdc74692e28d32853629e180b4b4c5159677).

## fix(syscall): prctl(PR_CAP_AMBIENT) returns EINVAL

**Summary.** `sys_prctl` (src/sys_proc.c:4343) passes `PR_CAPBSET_READ`
and `PR_CAPBSET_DROP` through to the host (src/sys_proc.c:4463). It has
no case for `PR_CAP_AMBIENT` (47), so that option falls through to the
default EINVAL. The ambient set is host-process state just like the bounding
set. Programs that read it fail: XSH checks every capability with
`PR_CAP_AMBIENT_IS_SET` before it starts an applet and aborts with
`linux-capabilities: Invalid argument`.

**Reproduction.**

```c
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/prctl.h>

int main(void) {
    long r = prctl(47 /* PR_CAP_AMBIENT */, 1 /* IS_SET */, 0, 0, 0);
    printf("is_set 0: %s\n", r < 0 ? strerror(errno) : "0");
    return 0;
}
```

The base prints `is_set 0: Invalid argument`. The fix prints
`is_set 0: 0`, matching the fork's qemu-user oracle.

**Fix.** Forward `PR_CAP_AMBIENT` with its four arguments to the host
prctl, as the bounding-set cases already do
(laputa-systems/arm64emu-user@a16d790fadeeae7670fac0ea4069a6636b8d23bb). The
fork's `tests/c/capambient.c` covers IS_SET over the capability range,
argument validation, LOWER, CLEAR_ALL and an unknown operation.

## fix(net): recv(MSG_TRUNC) on TCP overwrites the receive buffer

**Summary.** On a TCP socket, `MSG_TRUNC` discards the bytes (or, with
`MSG_PEEK`, counts them) without writing the caller's buffer. `sys_recvfrom`
(src/sys_net.c:443) receives into a staging buffer and `xfer_finish` copies
the stage back for the full returned length (src/sys_net.c:482), so the guest's buffer is
overwritten with the stage's zeros.

**Reproduction.** Connect a loopback TCP pair, send `abcdefgh`, fill a
4-byte buffer with 0xa5 and call `recv(fd, buf, 4, MSG_TRUNC)`. The full
program is the fork's `tests/fixtures/tcptrunc.c`. Native arm64 Linux
(7.3.7) prints `tcp_trunc=4 buf=a5a5a5a5`. The base prints
`tcp_trunc=4 buf=00000000`, and does the same with `MSG_PEEK`.

**Fix.** When the socket's protocol is TCP and `MSG_TRUNC` is set,
finish the transfer with a copy length of zero and still return the count
(laputa-systems/arm64emu-user@42f2985b3bf6aba6fce6fbdfd212da73102e461d).
The same path also skips the source-address copy: `recvfrom(fd, buf, 4,
MSG_TRUNC, &sa, &len)` with `len = 128` leaves `len` at 128, where the
kernel returns 0 for a connected TCP socket. The follow-up
(laputa-systems/arm64emu-user@89afefd446f889c539ed17aeaa7f74d5c468fca4) runs the address copy and returns
the count; the fixture's `recvfrom` row prints `tcp_trunc_from=4 addrlen=0`
natively and on the fix, and `addrlen=128` on the base.

## feat(syscall): fchmodat2 returns ENOSYS

**Summary.** `fchmodat2` (452) is listed as known but unimplemented
(src/syscall.c:358, src/syscall.c:395), so it returns ENOSYS, where
Linux 6.6 and later implement it.

**Reproduction.** `syscall(452, AT_FDCWD, "f", 0600, 0)` on an existing
file returns -1 ENOSYS on the base. It returns 0 natively and with the
fork's implementation
(laputa-systems/arm64emu-user@e29c1e5d3dbd965857a1cb71e9e030fa95aa55ab, test `tests/c/fchmodat2.c`).

## fix(ptrace): a followed thread's exec can swallow its creation event

**Summary.** With `PTRACE_O_TRACECLONE`, a new thread can publish its initial attach stop before its creator has reported `PTRACE_EVENT_CLONE`. In `sys_clone`, the new host thread wakes the creator through the startup futex and then parks in its initial stop at once (`ptrace_thread_child_stop`, src/sys_proc.c:878). The creator reports the clone event only after it returns from its futex wait (src/sys_proc.c:2001).

A tracer can therefore collect and resume the new thread first. If that thread then calls `execve`, the exec's takeover on the main thread releases the main thread's link, along with the clone stop it had not yet reported. The tracer never hears of the creation.

A kernel tracer sees the clone event first: the kernel's creator stops right after it wakes the new task, and the new task still has its `SIGSTOP` to take.

**Environment.** A static aarch64 build of arm64chroot (musl) on a native aarch64 host: an Apple M1 Max running Linux containers, with a `debian:stable-slim` container as uid 1000.

**Reproduction.** Run upstream's own `tests/ptrace/mtexec.c` in parallel loops. Built as a static aarch64 binary and run 1,000 times in 10 parallel loops, it failed once with `FAIL: not every thread creation was reported`. The fork's base failed 7 of 2,340 runs; some runs instead failed with `GETEVENTMSG is not the exec'ing thread's tid`, when the tracer read the event message after the takeover.

**Fix.** The new thread waits until the creator's clone stop is visible to the tracer's wait, and only then publishes its own initial stop. The creator's `clone()` still never waits for the tracer. The fixed build passed 3,000 of 3,000 runs (laputa-systems/arm64emu-user@7343c112cf2e8bf5c2bc5311433ec332e2369f02).

## fix(signal): a detached thread runs on through a group stop

**Summary.** When the last traced thread leaves a group stop that is still in force, `sig_jc_untraced` (src/signal.c:1687) hands the stop to the host with `kill(getpid(), SIGSTOP)` (src/signal.c:1697). That can happen through a detach or through the tracer's death.

`kill(2)` delivers the signal to the main thread, because `complete_signal` prefers the target task. A detaching thread other than the main thread therefore returns from `kill` and finds `jc_active` already cleared. It then runs guest code until the main thread's `do_signal_stop` reaches it. The kernel never lets a detached thread out of a group stop that is in force.

**Environment.** As above.

**Reproduction.** Run upstream's own `tests/ptrace/mtjobctl.c` in parallel loops. Built as a static aarch64 binary and run 240 times in 8 parallel loops, it failed 7 times with `counter after detach moving` (want `still`). Every failure was in the mode with both threads traced, and the counter had moved exactly once. The fork's base failed 11 of 480 paired runs.

**Fix.** Direct the `SIGSTOP` at the calling thread with `tgkill`. That thread dequeues it on its way out of the call, and a stop signal stops the whole group however it is directed. The fixed build passed 960 of 960 runs (laputa-systems/arm64emu-user@40d80f7ffe3160eda9fb685e7b014d788616979b).

## perf(proctab): every emulator start faults in the whole process registry

**Summary.** The shared process registry is `PROCTAB_MAX` (4096,
src/machine.h:1451) entries of about 19 KB each, 78 MB of shared anonymous
memory. `entry_of`, `proctab_register`'s search, `proctab_has`,
`proctab_get` and four more lookups walk all 4096 entries and read each
entry's pid (one such loop is at src/proctab.c:591). In a fresh registry each
read faults in a page: about 4,100 minor faults and 4 ms at every emulator
start, which is more than the whole run of a short program.

**Measurement.** `busybox sh -c 'echo hi; /bin/true'` under
`arm64chroot -j`: minor faults drop from 5,260 to 1,165. Startup CPU for a
static hello-world drops from 10.7 ms to 1.3 ms (median of 15 interleaved
rounds on a 32-core x86_64 host), together with the next fix.

**Fix.** Slots are claimed first-fit, and each claim raises the high-water
mark before the pid is published. A lookup for a published pid can therefore
stop at `slots_used()`, as `proctab_chldact` already does
(laputa-systems/arm64emu-user@5eedf15b5199e585883edd0eb76244c29f7fa300).

## perf(mem): address-space teardown scans the whole level-1 page table

**Summary.** `as_destroy` (src/mem.c:2441) frees page tables by reading
all 2M entries (16 MiB) of the level-1 table. It runs at every execve,
including the first one, where the read faults in 4,096 zero pages: about
3 ms per exec.

**Measurement.** The fork's `A64_PROFILE` phase timer on
`busybox sh -c 'echo hi; /bin/true'`: address-space reset goes from
3.1 ms to 0.04 ms for the first image and 0.13 ms after an execve.

**Fix.** Keep a bitmap with one bit per non-NULL level-1 slot, set and
cleared where `pte_put_one` allocates and frees a table, and free only
the tables it marks
(laputa-systems/arm64emu-user@8b8ad08d71f304584d0cd08320534aec01c95b92).

## feat(syscall): syscalls the Crabc corpus needs return ENOSYS

**Summary.** These are unimplemented at the pinned commit, and a
real-world test corpus (crabc-rs) fails on each of them where native arm64
passes:

- POSIX message queues (`mq_open` and the rest, 180–185)
- `tee`, `vmsplice` and `remap_file_pages`
- `clock_settime` and `settimeofday` (the kernel's error order matters:
  EINVAL for a clock with no setter comes before EFAULT for a bad pointer)
- the ioctls `TIOCGPTPEER`, `SIOCATMARK` and `TIOCEXCL`/`TIOCNXCL`/`TIOCGEXCL`

The fork implements them with tests whose expected output was captured on
native arm64 Linux (laputa-systems/arm64emu-user commits
e6ceae6d2d176ea971fb2bbf0e70367b2a2b0360,
1630a867544b56c79b31cd7621e834e9dc1318d7 and
a2d0a08b9d63dc5652d51a4f7c6671a96137e5a4). These are feature
requests, not defects. Post them only if upstream wants them.
