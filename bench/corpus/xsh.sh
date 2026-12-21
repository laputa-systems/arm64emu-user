#!/bin/sh
# xsh.sh native|chroot CORPUS OUT [STRIDE] [ROOTFS EMU]: run every STRIDE-th
# XSH test of the pinned release (default 10), natively on an aarch64 host or
# under arm64chroot -j --strict on any other. Writes OUT/xsh.log. --strict ends
# a guest process at its first unsupported feature (exit status 70), so a test
# that reaches one fails instead of reading an emulator ENOSYS as the kernel's.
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
listed=$out/xsh-list.json
ids=$out/xsh-ids.json
(cd "$S" && CARGO_BIN_EXE_xsh=$B/xsh.a64 CARGO_BIN_EXE_xsht=$list "$list" test --list-json) > "$listed"
jq -c --arg ex "$XSH_EXCLUDE" --argjson s "$stride" \
    '[.[] | select(test($ex) | not)] | [to_entries[] | select(.key % $s == 0) | .value]' \
    "$listed" > "$ids"
jq -e 'length > 0' "$ids" > /dev/null || { echo "xsh: no test ids selected" >&2; exit 1; }
jobs=$(nproc)
set +e
case $mode in
native)
    (cd "$S" && CARGO_BIN_EXE_xsh=$B/xsh.a64 CARGO_BIN_EXE_xsht=$B/xsht.a64 \
        "$B/xsht.a64" test --jobs "$jobs" --timeout 600s --exact-ids-file "$ids") > "$out/xsh.log" 2>&1 ;;
chroot)
    rootfs=$5 emu=$6
    mkdir -p "$rootfs$C" "$rootfs$out"
    "$emu" -j --strict -b "$C:$C" -b "$out:$out" -w "$S" -E HOME=/home/fleet -E TMPDIR=/tmp \
        -E "CARGO_BIN_EXE_xsh=$B/xsh.a64" -E "CARGO_BIN_EXE_xsht=$B/xsht.a64" \
        "$rootfs" "$B/xsht.a64" test --jobs "$jobs" --timeout 600s --exact-ids-file "$ids" \
        > "$out/xsh.log" 2>&1 ;;
esac
rc=$?
set -e
tail -1 "$out/xsh.log"
grep -q '^test result:' "$out/xsh.log" || { echo "xsh: no result line (exit $rc)"; exit 1; }
