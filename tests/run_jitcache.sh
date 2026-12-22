#!/bin/sh
# JIT code cache capacity: a thread whose working set is large must not
# discard its translations and translate them again. A64_JIT_STATS counts
# the blocks translated and why translations were flushed.
# Usage: tests/run_jitcache.sh [./arm64chroot]
set -u
EMU=${1:-./arm64chroot}

cd "$(dirname "$0")/.." || exit 1
# shellcheck source=hostenv.sh
. tests/hostenv.sh
[ "$A64_HOST_ARCH" = x86_64 ] || { echo "SKIP jitcache: x86-64 hosts only"; exit 0; }
[ -n "$AGCC" ] || { echo "SKIP jitcache: no aarch64 C compiler"; exit 0; }
[ "${A64_ORACLE:-auto}" = recorded ] && { echo "SKIP jitcache: needs a compiler"; exit 0; }

T=$(mktemp -d "${TMPDIR:-/tmp}/a64jitcache.XXXXXX") || exit 1
trap 'rm -rf "$T"' EXIT
trap 'rm -rf "$T"; trap - INT; kill -s INT $$' INT
trap 'rm -rf "$T"; trap - TERM; kill -s TERM $$' TERM
pass=0 fail=0
ok() { pass=$((pass+1)); echo "PASS jitcache/$1"; }
bad() { fail=$((fail+1)); echo "FAIL jitcache/$1 ($2)"; }

"$AGCC" -march=armv8.1-a -DUSERMODE -static -nostdlib -Wl,-N -o "$T/bigws.bin" tests/jitcache/bigws.S 2>/dev/null || {
    bad "build bigws" "$AGCC failed"
    echo "== jitcache: $pass passed, $fail failed =="
    exit 1
}

# run [env...]: status in $rc, counters from the stats line in $translated,
# $flushes and $bytes (flushes for lack of code space)
run() {
    env "$@" A64_JIT_STATS=1 "$EMU" --jit / "$T/bigws.bin" >/dev/null 2>"$T/err"
    rc=$?
    stats=$(sed -n 's/.*\] \([0-9][0-9]*\) blocks translated, \([0-9][0-9]*\) flushes (arena [0-9]*, edges [0-9]*, code bytes \([0-9][0-9]*\),.*/\1 \2 \3/p' "$T/err" | tail -n 1)
    translated=x flushes=x bytes=x
    if [ -n "$stats" ]; then
        # shellcheck disable=SC2086
        set -- $stats
        translated=$1 flushes=$2 bytes=$3
    fi
}

run A64_UNUSED=1
if [ "$rc" = 0 ] && [ "$translated" != x ] && [ "$translated" -lt 130000 ] && [ "$flushes" = 0 ]; then
    ok "a 100000-block working set is translated once (translated=$translated flushes=$flushes)"
else
    bad "a 100000-block working set is translated once" "rc=$rc translated=$translated flushes=$flushes"
fi

run A64_JIT_MB=2
if [ "$rc" = 0 ] && [ "$bytes" != x ] && [ "$bytes" -ge 1 ] && [ "$translated" -gt 130000 ]; then
    ok "a 2 MiB cache flushes for lack of code space (flushes=$flushes, of which code bytes=$bytes)"
else
    bad "a 2 MiB cache flushes for lack of code space" "rc=$rc translated=$translated flushes=$flushes bytes=$bytes"
fi

echo "== jitcache: $pass passed, $fail failed =="
[ "$fail" = 0 ]
