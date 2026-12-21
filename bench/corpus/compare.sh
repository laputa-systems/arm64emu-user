#!/bin/sh
# compare.sh NATIVE CHROOT: a Markdown summary of both runs and of the tests
# that pass natively and fail (or never report) under arm64chroot, and the
# unsupported features arm64chroot reported.
set -eu
nat=$1 emu=$2
crabc() { # dir -> "binary::test result" lines
    for f in "$1"/crabc/*.txt; do
        n=$(basename "$f" .txt)
        sed -n "s/^test \(.*\) \.\.\. \(ok\|FAILED\|ignored\)$/$n::\1 \2/p" "$f"
    done | sort
}
xsh() { [ -f "$1/xsh.log" ] || return 0; sed -n 's/^\([^ ]*::[^ ]*\) \.\.\. \([A-Za-z]*\).*/\1 \2/p' "$1/xsh.log" | sort; }
count() { awk '{c[$2]++} END {for (k in c) printf "%s=%d ", k, c[k]}'; }
tmp=$(mktemp -d)
for s in crabc xsh; do
    $s "$nat" > "$tmp/$s.nat"
    $s "$emu" > "$tmp/$s.emu"
    echo "### $s"
    echo
    echo "| run | results |"
    echo "|---|---|"
    echo "| native arm64 | $(count < "$tmp/$s.nat") |"
    echo "| arm64chroot | $(count < "$tmp/$s.emu") |"
    echo
    echo "Pass natively, not under arm64chroot:"
    echo
    echo '```'
    awk 'NR == FNR { e[$1] = $2; next } $2 == "ok" && e[$1] != "ok" { print $1, (e[$1] == "" ? "missing" : e[$1]) }' \
        "$tmp/$s.emu" "$tmp/$s.nat"
    echo '```'
    echo
done
echo "### unsupported features reported by arm64chroot"
echo
echo '```'
cat "$emu/xsh.log" "$emu"/crabc/*.txt 2>/dev/null |
    sed -n 's/^arm64chroot: \(unsupported .*\) at pc=.*/\1/p' | sort | uniq -c | sort -rn
echo '```'
rm -rf "$tmp"
