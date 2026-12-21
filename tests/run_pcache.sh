#!/bin/sh
# Persistent translation cache (A64_PCACHE) under --jit: the cache must never
# change what a guest does, must fall back to translation on anything it
# cannot trust, and must stay bounded. The oracle is the same emulator without
# the cache. Usage: tests/run_pcache.sh [./arm64chroot]
set -u
EMU=${1:-./arm64chroot}

cd "$(dirname "$0")/.." || exit 1
# shellcheck source=hostenv.sh
. tests/hostenv.sh
[ "$A64_HOST_ARCH" = x86_64 ] || { echo "SKIP pcache: x86-64 hosts only"; exit 0; }
[ -n "$AGCC" ] || { echo "SKIP pcache: no aarch64 C compiler"; exit 0; }
[ "${A64_ORACLE:-auto}" = recorded ] && { echo "SKIP pcache: needs a compiler"; exit 0; }

T=$(mktemp -d "${TMPDIR:-/tmp}/a64pcache.XXXXXX") || exit 1
case $T in /*) ;; *) T=$PWD/$T ;; esac
cleanup() { rm -rf "$T"; }
trap cleanup EXIT
trap 'cleanup; trap - INT; kill -s INT $$' INT
trap 'cleanup; trap - TERM; kill -s TERM $$' TERM
pass=0 fail=0

ok() { pass=$((pass+1)); echo "PASS pcache/$1"; }
bad() { fail=$((fail+1)); echo "FAIL pcache/$1 ($2)"; }

build() {   # build <src> <out> [-D...]
    s=$1 o=$2; shift 2
    "$AGCC" -march=armv8.1-a -DUSERMODE -static -nostdlib -Wl,-N "$@" -o "$o" "$s" 2>/dev/null
}

# run <cache|-> <verify> <bin>: stdout, then rc, in $T/out; stderr in $T/err
run() {
    rc_c=$1 rc_v=$2 rc_b=$3
    if [ "$rc_c" = - ]; then
        env -u A64_PCACHE -u A64_PCACHE_VERIFY A64_PCACHE_STATS=1 "$EMU" --jit / "$rc_b" >"$T/out" 2>"$T/err"
    else
        A64_PCACHE=$rc_c A64_PCACHE_VERIFY=$rc_v A64_PCACHE_STATS=1 "$EMU" --jit / "$rc_b" >"$T/out" 2>"$T/err"
    fi
    echo "rc=$?" >>"$T/out"
}
stat() {   # stat <field>: the last stats line's counter, 0 if absent
    sv=$(sed -n "s/.*[[:space:]]$1=\([0-9][0-9]*\).*/\1/p" "$T/err" | tail -n 1)
    echo "${sv:-0}"
}
segs() {
    n=0
    for f in "$1"/*/*.seg; do
        if [ -e "$f" ]; then n=$((n+1)); fi
    done
    echo "$n"
}
out() { cat "$T/out"; }

corpus="hello alu simd predec tbi round3 m23_jitpar"
mkdir "$T/bin"
built=
for n in $corpus; do
    if build "tests/asm/$n.S" "$T/bin/$n.bin"; then built="$built $n"
    else bad "build $n" "$AGCC failed"; fi
done
if build tests/pcache/smc.S "$T/bin/smc.bin"; then built="$built smc"
else bad "build smc" "$AGCC failed"; fi

cache=$T/cache
for n in $built; do
    b=$T/bin/$n.bin
    run - 0 "$b"; ref=$(out)
    run "$cache" 0 "$b"; cold=$(out); cm=$(stat misses)
    run "$cache" 0 "$b"; warm=$(out); wh=$(stat hits); wm=$(stat misses)
    run "$cache" 1 "$b"; ver=$(out); vh=$(stat hits)
    if [ "$ref" = "$cold" ] && [ "$ref" = "$warm" ] && [ "$ref" = "$ver" ] &&
       [ "$cm" -gt 0 ] && [ "$wh" -gt 0 ] && [ "$vh" -gt 0 ]; then
        ok "equal $n (cold misses=$cm, warm hits=$wh misses=$wm)"
    else
        bad "equal $n" "ref/cold/warm/verify differ or no hits: misses=$cm hits=$wh,$vh"
    fi
done
if [ "$(segs "$cache")" -ge 1 ]; then ok "segments written"
else bad "segments written" "none in $cache"; fi

ref=$("$EMU" --jit / "$T/bin/smc.bin" >/dev/null 2>&1; echo "rc=$?")
if [ "$ref" = rc=33 ]; then ok "smc reference"; else bad "smc reference" "$ref"; fi
run "$cache" 0 "$T/bin/smc.bin"
if [ "$(out)" = rc=33 ] && [ "$(stat hits)" -gt 0 ]; then ok "smc warm"
else bad "smc warm" "$(out) hits=$(stat hits)"; fi

# default off: no cache without A64_PCACHE, and a relative path is refused
run - 0 "$T/bin/hello.bin"
if ! grep -q a64pcache "$T/err"; then ok "off by default"
else bad "off by default" "stats line without A64_PCACHE"; fi
here=$PWD
( cd "$T" && A64_PCACHE=rel A64_PCACHE_STATS=1 "$here/$EMU" --jit / "$T/bin/hello.bin" >"$T/out" 2>"$T/err"; echo "rc=$?" >>"$T/out" )
if grep -q absolute "$T/err" && [ ! -e "$T/rel" ]; then ok "relative path refused"
else bad "relative path refused" "$(cat "$T/err")"; fi

# a rebuilt binary: same path, size and mtime, different code
sb=$T/stale.bin
if build tests/pcache/stale.S "$sb" -DV=1; then
    cp -p "$sb" "$T/stale1.bin"
    touch -r "$T/stale1.bin" "$sb"
else
    bad "build stale" "$AGCC failed"
fi
rm -rf "$T/sc"
run "$T/sc" 0 "$sb"; r1=$(out)
build tests/pcache/stale.S "$sb" -DV=2
touch -r "$T/stale1.bin" "$sb"
if [ "$(wc -c <"$sb")" = "$(wc -c <"$T/stale1.bin")" ]; then ok "stale fixture same size"
else bad "stale fixture same size" "sizes differ"; fi
run "$T/sc" 0 "$sb"; r2=$(out); st=$(stat stale)
run "$T/sc" 1 "$sb"; r3=$(out); h3=$(stat hits)
if [ "$r1" = rc=1 ] && [ "$r2" = rc=2 ] && [ "$r3" = rc=2 ] && [ "$st" -ge 1 ] && [ "$h3" -gt 0 ]; then
    ok "stale binary detected"
else
    bad "stale binary detected" "rc $r1/$r2/$r3 stale=$st hits=$h3"
fi

# several variants of one image accumulate segments, then compact
rm -rf "$T/cc"
for v in 1 2 3 4 5 6; do
    build tests/pcache/stale.S "$sb" -DV=$v
    touch -r "$T/stale1.bin" "$sb"
    run "$T/cc" 0 "$sb"
    if [ "$(out)" != "rc=$v" ]; then bad "variant $v" "$(out)"; fi
done
if [ "$(segs "$T/cc")" -lt 5 ]; then ok "variants compact"
else bad "variants compact" "$(segs "$T/cc") segments"; fi
build tests/pcache/stale.S "$sb" -DV=1
touch -r "$T/stale1.bin" "$sb"
run "$T/cc" 0 "$sb"
if [ "$(out)" = rc=1 ] && [ "$(stat hits)" -gt 0 ] && [ "$(stat misses)" = 0 ]; then
    ok "compaction keeps variants"
else
    bad "compaction keeps variants" "hits=$(stat hits) misses=$(stat misses)"
fi

# tamper: every damaged cache falls back to translation with the same result
fresh() {
    rm -rf "$T/tc"
    run "$T/tc" 0 "$T/bin/hello.bin"
    for seg in "$T"/tc/*/*.seg; do break; done
}
run - 0 "$T/bin/hello.bin"; ref=$(out)
flip() { printf '\377' | dd of="$seg" bs=1 seek="$1" conv=notrunc 2>/dev/null; }
trunc() { head -c "$1" "$seg" >"$seg.n" && mv "$seg.n" "$seg" && chmod 600 "$seg"; }
flipcode() {
    read -r nr nf <<EOF
$(od -An -tu4 -j168 -N8 "$seg")
EOF
    flip $((120 + 64 + (4 * (nr + 2 * nf) + 7) / 8 * 8 + 1))
}
tamper() {   # tamper <name> <counter that must rise, or empty> <cmd...>
    n=$1 f=$2; shift 2
    fresh
    "$@"
    run "$T/tc" 0 "$T/bin/hello.bin"
    good=0
    if [ "$(out)" = "$ref" ] && { [ "$f" = corrupt ] || [ "$(stat hits)" = 0 ]; }; then
        if [ -z "$f" ] || [ "$(stat "$f")" -ge 1 ]; then good=1; fi
    fi
    if [ "$good" = 1 ]; then ok "tamper $n"
    else bad "tamper $n" "out=$(out) hits=$(stat hits) counter=$f"; fi
}
tamper "entry header byte" corrupt flip 164
tamper "code byte" corrupt flipcode
tamper "table byte" segs_bad flip 60
tamper "truncated" segs_bad trunc 100
gw_segment() { chmod g+w "$seg"; }
gw_partition() { chmod g+w "$(dirname "$seg")"; }
gw_root() { chmod g+w "$T/tc"; }
tamper "group-writable segment" segs_bad gw_segment
tamper "group-writable partition" "" gw_partition
tamper "group-writable root" "" gw_root
rm -rf "$T/tc"; ln -s "$T/cache" "$T/tc"
run "$T/tc" 0 "$T/bin/hello.bin"
if [ "$(out)" = "$ref" ] && [ "$(stat hits)" = 0 ]; then ok "tamper symlinked root"
else bad "tamper symlinked root" "hits=$(stat hits)"; fi
rm -f "$T/tc"

# concurrent writers in one cold cache: same results, no leftovers
rm -rf "$T/mc"
for round in 1 2; do
    for n in $built; do
        i=0
        while [ $i -lt 4 ]; do
            ( A64_PCACHE=$T/mc "$EMU" --jit / "$T/bin/$n.bin" >"$T/c.$n.$round.$i" 2>/dev/null; echo "rc=$?" >>"$T/c.$n.$round.$i" ) &
            i=$((i+1))
        done
    done
    wait
done
cbad=
for n in $built; do
    run - 0 "$T/bin/$n.bin"
    for f in "$T/c.$n."*; do
        if ! cmp -s "$f" "$T/out"; then cbad="$cbad $f"; fi
    done
done
if [ -z "$cbad" ]; then ok "concurrent writers agree"; else bad "concurrent writers agree" "differ:$cbad"; fi
left=0
for f in "$T"/mc/*/.tmp.*; do
    if [ -e "$f" ]; then left=$((left+1)); fi
done
if [ "$left" = 0 ]; then ok "concurrent writers leave no temp files"
else bad "concurrent writers leave no temp files" "$left left"; fi
for n in $built; do
    run "$T/mc" 1 "$T/bin/$n.bin"
    if [ "$(stat hits)" -gt 0 ] && [ "$(stat corrupt)" = 0 ]; then ok "concurrent cache serves $n"
    else bad "concurrent cache serves $n" "hits=$(stat hits) corrupt=$(stat corrupt)"; fi
done

# size bound: only the newest segment survives a one-byte limit, results stay right
rm -rf "$T/ec"
for n in hello alu predec; do
    A64_PCACHE_MAX_BYTES=1 A64_PCACHE=$T/ec "$EMU" --jit / "$T/bin/$n.bin" >/dev/null 2>&1
done
if [ "$(segs "$T/ec")" = 1 ]; then ok "size bound evicts oldest"
else bad "size bound evicts oldest" "$(segs "$T/ec") segments"; fi
run "$T/ec" 0 "$T/bin/predec.bin"
if [ "$(stat hits)" -gt 0 ]; then ok "size bound keeps newest"; else bad "size bound keeps newest" "no hits"; fi
run "$T/ec" 0 "$T/bin/hello.bin"; hello=$(out)
run - 0 "$T/bin/hello.bin"
if [ "$hello" = "$(out)" ]; then ok "evicted image still runs"; else bad "evicted image still runs" "output differs"; fi

echo "== pcache: $pass passed, $fail failed =="
[ "$fail" = 0 ]
