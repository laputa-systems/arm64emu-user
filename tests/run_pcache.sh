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

# run <cache|-> <verify> <bin> [arg]: stdout, then rc, in $T/out; stderr in $T/err
run() {
    rc_c=$1 rc_v=$2 rc_b=$3
    if [ "$rc_c" = - ]; then
        env -u A64_PCACHE -u A64_PCACHE_VERIFY A64_PCACHE_STATS=1 "$EMU" --jit / "$rc_b" ${4:+"$4"} >"$T/out" 2>"$T/err"
    else
        A64_PCACHE=$rc_c A64_PCACHE_VERIFY=$rc_v A64_PCACHE_STATS=1 "$EMU" --jit / "$rc_b" ${4:+"$4"} >"$T/out" 2>"$T/err"
    fi
    echo "rc=$?" >>"$T/out"
}
stat() {   # stat <field>: the last stats line's counter, 0 if absent
    sv=$(sed -n "s/.*[[:space:]]$1=\([0-9][0-9]*\).*/\1/p" "$T/err" | tail -n 1)
    echo "${sv:-0}"
}
stat_sum() {   # stat_sum <field>: the counter summed over every process's stats line
    sed -n "s/.*[[:space:]]$1=\([0-9][0-9]*\).*/\1/p" "$T/err" | { s=0; while read -r v; do s=$((s+v)); done; echo "$s"; }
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
for n in smc smc2 fpmode threads; do
    if build "tests/pcache/$n.S" "$T/bin/$n.bin"; then built="$built $n"
    else bad "build $n" "$AGCC failed"; fi
done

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

# the rewritten word is not the first of its block
run "$cache" 0 "$T/bin/smc2.bin"
if [ "$(out)" = rc=33 ] && [ "$(stat hits)" -gt 0 ]; then ok "smc later word, warm"
else bad "smc later word, warm" "$(out) hits=$(stat hits)"; fi

# FPCR.FZ set in the middle of a run: the same code is translated twice, once
# per mode, and replay must not mix them up
run - 0 "$T/bin/fpmode.bin"
if [ "$(out)" = rc=1 ]; then ok "fpmode reference"; else bad "fpmode reference" "$(out)"; fi
run "$cache" 0 "$T/bin/fpmode.bin"
if [ "$(out)" = rc=1 ] && [ "$(stat hits)" -gt 0 ]; then ok "fpmode warm"
else bad "fpmode warm" "$(out) hits=$(stat hits)"; fi

# default off: no cache without A64_PCACHE, and a relative path is refused
run - 0 "$T/bin/hello.bin"
if ! grep -q a64pcache "$T/err"; then ok "off by default"
else bad "off by default" "stats line without A64_PCACHE"; fi
here=$PWD
( cd "$T" && A64_PCACHE=rel A64_PCACHE_STATS=1 "$here/$EMU" --jit / "$T/bin/hello.bin" >"$T/out" 2>"$T/err"; echo "rc=$?" >>"$T/out" )
if grep -q absolute "$T/err" && [ ! -e "$T/rel" ]; then ok "relative path refused"
else bad "relative path refused" "$(cat "$T/err")"; fi

# a rebuilt binary: same path, size and mtime, different code. The second
# fixture changes a word that is not the first of its block.
sb=$T/stale.bin
stale_check() {   # stale_check <label> <source>
    sl=$1 ss=$2
    if build "$ss" "$sb" -DV=1; then
        cp -p "$sb" "$T/stale1.bin"
        touch -r "$T/stale1.bin" "$sb"
    else
        bad "build $sl" "$AGCC failed"
        return
    fi
    rm -rf "$T/sc"
    run "$T/sc" 0 "$sb"; r1=$(out)
    build "$ss" "$sb" -DV=2
    touch -r "$T/stale1.bin" "$sb"
    if [ "$(wc -c <"$sb")" = "$(wc -c <"$T/stale1.bin")" ]; then ok "$sl fixture same size"
    else bad "$sl fixture same size" "sizes differ"; fi
    run "$T/sc" 0 "$sb"; r2=$(out); st=$(stat stale)
    run "$T/sc" 1 "$sb"; r3=$(out); h3=$(stat hits)
    if [ "$r1" = rc=1 ] && [ "$r2" = rc=2 ] && [ "$r3" = rc=2 ] && [ "$st" -ge 1 ] && [ "$h3" -gt 0 ]; then
        ok "$sl detected"
    else
        bad "$sl detected" "rc $r1/$r2/$r3 stale=$st hits=$h3"
    fi
}
stale_check "stale binary" tests/pcache/stale.S
stale_check "stale binary, later word" tests/pcache/stale2.S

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


# a cache recorded under one code generator setting is not read under another
for knob in A64_JIT_NOFUSE A64_JIT_NOVRA; do
    for n in alu simd; do
        b=$T/bin/$n.bin
        rm -rf "$T/kc"
        run - 0 "$b"; ref=$(out)
        ( export "$knob=1"; run "$T/kc" 0 "$b" ); cold=$(out)
        run "$T/kc" 0 "$b"; other=$(out); oh=$(stat hits)
        ( export "$knob=1"; run "$T/kc" 0 "$b" ); same=$(out); sh_=$(stat hits)
        run "$T/kc" 0 "$b"; back=$(out); bh=$(stat hits)
        if [ "$ref" = "$cold" ] && [ "$ref" = "$other" ] && [ "$ref" = "$same" ] && [ "$ref" = "$back" ] &&
           [ "$oh" = 0 ] && [ "$sh_" -gt 0 ] && [ "$bh" -gt 0 ]; then
            ok "key covers $knob ($n)"
        else
            bad "key covers $knob ($n)" "hits under the other setting=$oh, same=$sh_, back=$bh"
        fi
    done
done

# verify mode must be able to fail: a segment whose code was altered and
# re-sealed passes every check but the retranslation
HCC=$(command -v "${CC:-cc}" 2>/dev/null || command -v gcc 2>/dev/null || true)
if [ -n "$HCC" ] && "$HCC" -O1 -o "$T/forge" tests/pcache/forge.c 2>/dev/null; then
    fresh
    "$T/forge" "$seg" >/dev/null
    run "$T/tc" 1 "$T/bin/hello.bin"
    if grep -q "pcache verify" "$T/err" && [ "$(tail -n 1 "$T/out")" = rc=134 ]; then
        ok "verify aborts on a re-sealed segment"
    else
        bad "verify aborts on a re-sealed segment" "$(tail -n 1 "$T/out"): $(head -c 200 "$T/err")"
    fi
else
    echo "SKIP pcache/verify abort: no host C compiler"
fi

# a symlinked segment or partition is not followed
run - 0 "$T/bin/hello.bin"; ref=$(out)
fresh
mv "$seg" "$T/seg.copy" && ln -s "$T/seg.copy" "$seg"
run "$T/tc" 0 "$T/bin/hello.bin"
if [ "$(out)" = "$ref" ] && [ "$(stat hits)" = 0 ] && [ "$(stat segs_bad)" -ge 1 ]; then ok "symlinked segment"
else bad "symlinked segment" "hits=$(stat hits) segs_bad=$(stat segs_bad)"; fi
fresh
part=$(dirname "$seg")
mv "$part" "$T/part.copy" && ln -s "$T/part.copy" "$part"
run "$T/tc" 0 "$T/bin/hello.bin"
if [ "$(out)" = "$ref" ] && [ "$(stat hits)" = 0 ]; then ok "symlinked partition"
else bad "symlinked partition" "hits=$(stat hits)"; fi

# threads, and a fork that execs another cached program
b=$T/bin/threads.bin
run - 0 "$b"; ref=$(out)
if [ "$ref" != rc=80 ]; then bad "threads reference" "$ref"; fi
rm -rf "$T/pt"
run "$T/pt" 0 "$b"; cold=$(out)
run "$T/pt" 0 "$b"; warm=$(out); wh=$(stat hits)
run "$T/pt" 1 "$b"; ver=$(out)
if [ "$ref" = "$cold" ] && [ "$ref" = "$warm" ] && [ "$ref" = "$ver" ] && [ "$wh" -gt 0 ]; then
    ok "threads: cold, warm and verify agree"
else
    bad "threads: cold, warm and verify agree" "$ref/$cold/$warm/$ver hits=$wh"
fi
if build tests/pcache/chain.S "$T/bin/chain.bin"; then
    b=$T/bin/chain.bin h=$T/bin/hello.bin
    run - 0 "$b" "$h"; ref=$(out)
    rm -rf "$T/xc"
    run "$T/xc" 0 "$b" "$h"; cold=$(out)
    run "$T/xc" 0 "$b" "$h"; warm=$(out); wh=$(stat_sum hits)
    run "$T/xc" 1 "$b" "$h"; ver=$(out)
    if [ "$ref" = "$cold" ] && [ "$ref" = "$warm" ] && [ "$ref" = "$ver" ] && [ "$wh" -gt 0 ] &&
       [ "$(segs "$T/xc")" -ge 2 ]; then
        ok "fork and exec: cold, warm and verify agree"
    else
        bad "fork and exec: cold, warm and verify agree" "hits=$wh segments=$(segs "$T/xc")"
    fi
else
    bad "build chain" "$AGCC failed"
fi

# a dynamically linked guest: the program and its interpreter are cached, libc is not
export A64_TEST_ROOT="${A64_TEST_ROOT:-$PWD/tests/.cache/rootfs}"
GLIBC_ROOT=$A64_TEST_ROOT/glibc
[ -d "$GLIBC_ROOT/lib" ] || bash tests/setup_env.sh >/dev/null 2>&1
dyn=$GLIBC_ROOT/tmp/pcache_dyn.bin
if [ -d "$GLIBC_ROOT/lib" ] && "$AGCC" -O2 -o "$dyn" tests/pcache/dyn.c 2>/dev/null; then
    drun() {   # drun <cache|-> <verify>
        if [ "$1" = - ]; then
            env -u A64_PCACHE -u A64_PCACHE_VERIFY A64_PCACHE_STATS=1 "$EMU" --jit -0 /tmp/pcache_dyn.bin "$GLIBC_ROOT" /tmp/pcache_dyn.bin >"$T/out" 2>"$T/err"
        else
            A64_PCACHE=$1 A64_PCACHE_VERIFY=$2 A64_PCACHE_STATS=1 "$EMU" --jit -0 /tmp/pcache_dyn.bin "$GLIBC_ROOT" /tmp/pcache_dyn.bin >"$T/out" 2>"$T/err"
        fi
        echo "rc=$?" >>"$T/out"
    }
    rm -rf "$T/dc"
    drun - 0; ref=$(out)
    drun "$T/dc" 0; cold=$(out)
    drun "$T/dc" 0; warm=$(out); wh=$(stat hits); wm=$(stat misses)
    drun "$T/dc" 1; ver=$(out)
    if [ "$ref" = "$cold" ] && [ "$ref" = "$warm" ] && [ "$ref" = "$ver" ] && [ "$wh" -gt 0 ] &&
       grep -q '^dyn ' "$T/out"; then
        ok "dynamic guest: cold, warm and verify agree (warm hits=$wh misses=$wm)"
    else
        bad "dynamic guest: cold, warm and verify agree" "hits=$wh: $ref / $warm"
    fi
    rm -f "$dyn"
else
    echo "SKIP pcache/dynamic guest: no glibc rootfs or no dynamic aarch64 toolchain"
fi

# a cache the guest can reach is refused: it would run native code in the emulator
mkdir -p "$T/rfs/bin" "$T/bsrc"
cp "$T/bin/hello.bin" "$T/rfs/bin/h"
rrun() {   # rrun <cache> [emulator options...]
    rr_c=$1; shift
    A64_PCACHE=$rr_c A64_PCACHE_STATS=1 "$EMU" --jit "$@" "$T/rfs" /bin/h >"$T/out" 2>"$T/err"
    echo "rc=$?" >>"$T/out"
}
run - 0 "$T/bin/hello.bin"; ref=$(out)
rrun "$T/rfs/cache"
if [ "$(out)" = "$ref" ] && grep -q "reachable from the guest" "$T/err" && [ ! -e "$T/rfs/cache" ]; then
    ok "cache inside the rootfs refused"
else
    bad "cache inside the rootfs refused" "$(out): $(head -c 200 "$T/err")"
fi
rrun "$T/rfs/../rfs/cache"
if [ "$(out)" = "$ref" ] && [ ! -e "$T/rfs/cache" ]; then ok "cache inside the rootfs refused via .."
else bad "cache inside the rootfs refused via .." "$(out)"; fi
ln -s "$T/rfs" "$T/rfs.link"
rrun "$T/rfs.link/cache"
if [ "$(out)" = "$ref" ] && [ ! -e "$T/rfs/cache" ]; then ok "cache inside the rootfs refused via symlink"
else bad "cache inside the rootfs refused via symlink" "$(out)"; fi
rrun "$T/bsrc/cache" -b "$T/bsrc:/mnt"
if [ "$(out)" = "$ref" ] && grep -q "reachable from the guest" "$T/err" && [ ! -e "$T/bsrc/cache" ]; then
    ok "cache under a writable bind refused"
else
    bad "cache under a writable bind refused" "$(out): $(head -c 200 "$T/err")"
fi
rm -rf "$T/oc"
rrun "$T/oc"
rrun "$T/oc"
if [ "$(out)" = "$ref" ] && [ "$(stat hits)" -gt 0 ]; then ok "cache outside the rootfs works"
else bad "cache outside the rootfs works" "$(out) hits=$(stat hits)"; fi
rrun "$T/bsrc/cache" -b "$T/bsrc:/mnt:ro"
rrun "$T/bsrc/cache" -b "$T/bsrc:/mnt:ro"
if [ "$(out)" = "$ref" ] && [ "$(stat hits)" -gt 0 ]; then ok "cache under a read-only bind allowed"
else bad "cache under a read-only bind allowed" "$(out) hits=$(stat hits)"; fi

echo "== pcache: $pass passed, $fail failed =="
[ "$fail" = 0 ]
