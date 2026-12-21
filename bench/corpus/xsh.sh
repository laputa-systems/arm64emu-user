#!/bin/sh
# xsh.sh native|chroot CORPUS OUT [STRIDE] [ROOTFS EMU]: run every STRIDE-th
# XSH test of the pinned release (default 10), natively on an aarch64 host or
# under arm64chroot --strict on any other. Writes OUT/xsh.log.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
. "$here/pins.sh"
mode=$1 C=$2 stride=${4:-10}
mkdir -p "$3"
out=$(cd "$3" && pwd)
B=$C/xsh-bin
S=$C/xsh-src
list=$B/xsht.x64
[ "$(uname -m)" = aarch64 ] && list=$B/xsht.a64
ids=$out/xsh-ids.json
(cd "$S" && CARGO_BIN_EXE_xsh=$B/xsh.a64 CARGO_BIN_EXE_xsht=$list "$list" test --list-json) |
    sed 's/^\[//; s/\]$//' | tr ',' '\n' | grep -Ev "$XSH_EXCLUDE" |
    awk -v s="$stride" '(NR - 1) % s == 0' | paste -sd, - | sed 's/^/[/; s/$/]/' > "$ids"
jobs=$(nproc)
set +e
case $mode in
native)
    (cd "$S" && CARGO_BIN_EXE_xsh=$B/xsh.a64 CARGO_BIN_EXE_xsht=$B/xsht.a64 \
        "$B/xsht.a64" test --jobs "$jobs" --timeout 600s --exact-ids-file "$ids") > "$out/xsh.log" 2>&1 ;;
chroot)
    rootfs=$5 emu=$6
    "$emu" --strict -b "$C:$C" -b "$out:$out" -w "$S" -E HOME=/home/fleet -E TMPDIR=/tmp \
        -E CARGO_BIN_EXE_xsh=$B/xsh.a64 -E CARGO_BIN_EXE_xsht=$B/xsht.a64 \
        "$rootfs" "$B/xsht.a64" test --jobs "$jobs" --timeout 600s --exact-ids-file "$ids" \
        > "$out/xsh.log" 2>&1 ;;
esac
rc=$?
set -e
tail -1 "$out/xsh.log"
grep -q '^test result:' "$out/xsh.log" || { echo "xsh: no result line (exit $rc)"; exit 1; }
