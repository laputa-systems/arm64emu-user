#!/bin/sh
# crabc.sh native|chroot CORPUS OUT [ROOTFS EMU]: run each crabc-rs test
# binary once (one test thread, 300 s, then SIGKILL) from the crate
# directory. Writes OUT/crabc/<binary>.txt and OUT/crabc/exits.tsv.
set -eu
mode=$1 C=$2 out=$3
o=$out/crabc
mkdir -p "$o"
: > "$o/exits.tsv"
cwd=$C/crabc-src/crabc-rs
chmod +x "$C"/crabc-bin/*
[ "$mode" = chroot ] && mkdir -p "$4$C"
for b in "$C"/crabc-bin/tests_*.rs; do
    n=$(basename "$b")
    set +e
    case $mode in
    native) (cd "$cwd" && timeout -k 10 300 "$b" --test-threads=1) > "$o/$n.txt" 2>&1 < /dev/null ;;
    chroot) timeout -k 10 300 "$5" -j --strict -b "$C:$C" -w "$cwd" "$4" "$b" --test-threads=1 \
                > "$o/$n.txt" 2>&1 < /dev/null ;;
    esac
    printf '%s\t%s\n' "$n" "$?" >> "$o/exits.tsv"
    set -e
done
awk -F'\t' '$2 != 0' "$o/exits.tsv" | wc -l | sed 's/^/nonzero binaries: /'
