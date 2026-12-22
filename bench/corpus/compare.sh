#!/bin/sh
# compare.sh NATIVE CHROOT [BASELINE]: validate a corpus run against the
# committed baseline (or CORPUS_BASELINE), print the Markdown summary, and
# exit nonzero when the emulated run disagrees with the baseline, the baseline
# has a stale entry, logs are empty/truncated/unparsable, the selection changed,
# or the native oracle moved. See docs/corpus.md for the baseline format and
# update procedure.
set -eu
LC_ALL=C
export LC_ALL
nat=$1 emu=$2
here=$(cd "$(dirname "$0")" && pwd)
base=${3:-${CORPUS_BASELINE:-$here/baseline.txt}}

crabc() { # dir -> "binary::test<TAB>result" lines
    for f in "$1"/crabc/*.txt; do
        [ -f "$f" ] || continue
        n=$(basename "$f" .txt)
        sed -n "s/^test \(.*\) \.\.\. \(ok\|FAILED\|ignored\)$/$n::\1\t\2/p" "$f"
        printf '\n'
    done | awk 'NF' | sort
}
xsh() { # dir -> "test<TAB>result" lines
    [ -f "$1/xsh.log" ] || return 0
    sed -n 's/^\([^ ]*::[^ ]*\) \.\.\. \([A-Za-z]*\).*/\1\t\2/p' "$1/xsh.log" | sort
}
crabc_ids() { # dir -> every test name that starts a "test ..." line
    for f in "$1"/crabc/*.txt; do
        [ -f "$f" ] || continue
        n=$(basename "$f" .txt)
        sed -n "s/^test \(.*\) \.\.\..*$/$n::\1/p" "$f"
        printf '\n'
    done | awk 'NF' | sort -u
}
xsh_ids() {
    [ -f "$1/xsh.log" ] || return 0
    sed -n 's/^\([^ ]*::[^ ]*\) \.\.\..*$/\1/p' "$1/xsh.log" | sort -u
}
dedupe() { awk -F '\t' '{ r[$1] = $2 } END { for (k in r) print k "\t" r[k] }' | sort; }
count() { awk -F '\t' '{ c[$2]++ } END { for (k in c) printf "%s=%d ", k, c[k] }'; }

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' 0 1 2 3 15
: > "$tmp/errors"
: > "$tmp/native-changes"
: > "$tmp/emu-failures"
: > "$tmp/flaky-flips"

if [ ! -s "$base" ]; then
    echo "compare: baseline missing or empty: $base"
    exit 1
fi

validate_xsh() { # dir side
    d=$1 side=$2
    f=$d/xsh.log
    if [ ! -f "$f" ] || [ ! -s "$f" ]; then
        echo "xsh ($side): empty or missing log: $f" >> "$tmp/errors"
        return 0
    fi
    h=$(awk 'NF { print; exit }' "$f")
    n=$(printf '%s\n' "$h" | sed -n 's/^running \([0-9][0-9]*\) tests$/\1/p')
    if [ -z "$n" ]; then
        echo "xsh ($side): unparsable log $f: first non-empty line is not 'running N tests'" >> "$tmp/errors"
        return 0
    fi
    last=$(awk 'NF { l = $0 } END { print l }' "$f")
    sum=$(printf '%s\n' "$last" | sed -n 's/^test result: \(ok\|FAILED\)\. \([0-9][0-9]*\) passed; \([0-9][0-9]*\) failed; \([0-9][0-9]*\) skipped.*$/\2 \3 \4/p')
    if [ -z "$sum" ]; then
        echo "xsh ($side): truncated or unparsable log $f: no final 'test result:' line" >> "$tmp/errors"
        return 0
    fi
    sp=$(printf '%s\n' "$sum" | awk '{print $1}')
    sf=$(printf '%s\n' "$sum" | awk '{print $2}')
    ss=$(printf '%s\n' "$sum" | awk '{print $3}')
    xsh "$d" > "$tmp/xsh.$side.raw"
    awk -F '\t' -v side="$side" -v n="$n" -v sp="$sp" -v sf="$sf" -v ss="$ss" '
        { c[$2]++; total++ }
        END {
            ok = c["ok"] + 0
            failed = c["FAILED"] + c["TIMEOUT"]
            skipped = c["skipped"] + 0
            if (total != n)
                printf "xsh (%s): truncated or unparsable log: header says %d tests, parsed %d results\n", side, n, total
            if (ok != sp)
                printf "xsh (%s): truncated or unparsable log: summary says %d passed, parsed %d\n", side, sp, ok
            if (failed != sf)
                printf "xsh (%s): truncated or unparsable log: summary says %d failed, parsed %d failed/timeout\n", side, sf, failed
            if (skipped != ss)
                printf "xsh (%s): truncated or unparsable log: summary says %d skipped, parsed %d\n", side, ss, skipped
            if (n != sp + sf + ss)
                printf "xsh (%s): unparsable log: running count %d != summary total %d\n", side, n, sp + sf + ss
        }
    ' "$tmp/xsh.$side.raw" >> "$tmp/errors"
}

validate_crabc() { # dir side
    d=$1 side=$2
    if [ ! -d "$d/crabc" ]; then
        echo "crabc ($side): empty or missing log directory $d/crabc" >> "$tmp/errors"
        return 0
    fi
    found=0
    for f in "$d"/crabc/*.txt; do
        [ -f "$f" ] || continue
        found=1
        b=$(basename "$f" .txt)
        if [ ! -s "$f" ]; then
            echo "crabc ($side): empty log $b" >> "$tmp/errors"
            continue
        fi
        h=$(awk 'NF { print; exit }' "$f")
        n=$(printf '%s\n' "$h" | sed -n 's/^running \([0-9][0-9]*\) tests\?$/\1/p')
        if [ -z "$n" ]; then
            echo "crabc ($side): unparsable log $b: first non-empty line is not 'running N tests'" >> "$tmp/errors"
            continue
        fi
        rl=$(awk '/^test result:/ { l = $0 } END { print l }' "$f")
        if [ -z "$rl" ]; then
            printf '%s\n' "$b" >> "$tmp/crabc.incomplete.$side"
            continue
        fi
        sum=$(printf '%s\n' "$rl" | awk '
            { p = f = g = 0
              for (i = 1; i <= NF; i++) {
                  if ($i == "passed;") p = $(i-1)
                  if ($i == "failed;") f = $(i-1)
                  if ($i == "ignored;") g = $(i-1)
              }
              print p + f + g
            }')
        if [ "$sum" != "$n" ]; then
            echo "crabc ($side): truncated or unparsable log $b: header says $n tests, final summary says $sum" >> "$tmp/errors"
        fi
    done
    if [ "$found" = 0 ]; then
        echo "crabc ($side): empty or missing logs in $d/crabc" >> "$tmp/errors"
    fi
}

: > "$tmp/crabc.incomplete.nat"
: > "$tmp/crabc.incomplete.emu"
validate_xsh "$nat" native
validate_xsh "$emu" emulated
validate_crabc "$nat" native
validate_crabc "$emu" emulated

crabc "$nat" > "$tmp/crabc.nat.raw"
crabc "$emu" > "$tmp/crabc.emu.raw"
dedupe < "$tmp/crabc.nat.raw" > "$tmp/crabc.nat"
dedupe < "$tmp/crabc.emu.raw" > "$tmp/crabc.emu"
if [ ! -f "$tmp/xsh.nat.raw" ]; then xsh "$nat" > "$tmp/xsh.nat.raw"; fi
if [ ! -f "$tmp/xsh.emu.raw" ]; then xsh "$emu" > "$tmp/xsh.emu.raw"; fi
dedupe < "$tmp/xsh.nat.raw" > "$tmp/xsh.nat"
dedupe < "$tmp/xsh.emu.raw" > "$tmp/xsh.emu"
crabc_ids "$nat" > "$tmp/crabc.nat.ids"
crabc_ids "$emu" > "$tmp/crabc.emu.ids"
xsh_ids "$nat" > "$tmp/xsh.nat.ids"
xsh_ids "$emu" > "$tmp/xsh.emu.ids"

meta() { # prefix key -> value
    awk -v prefix="$1" -v key="$2" '
        index($0, "# " prefix " ") == 1 {
            for (i = 1; i <= NF; i++) {
                split($i, a, "=")
                if (a[1] == key) { print a[2]; exit }
            }
        }
    ' "$base"
}
section() { # name -> section lines
    awk -v want="[$1]" '
        /^#/ { next }
        /^\[/ { inside = ($0 == want); next }
        inside && NF { print }
    ' "$base"
}

for sec in xsh crabc native-xsh native-crabc xsh-flaky crabc-flaky; do
    section "$sec" > "$tmp/base.$sec"
done

sel_tests=$(meta selection-xsh tests)
sel_stride=$(meta selection-xsh stride)
sel_hash=$(meta selection-xsh ids-sha256)
nat_xsh_count=$(meta native-xsh count)
nat_xsh_digest=$(meta native-xsh digest)
nat_crabc_count=$(meta native-crabc count)
nat_crabc_digest=$(meta native-crabc digest)
if [ -z "$sel_tests" ] || [ -z "$sel_stride" ] || [ -z "$sel_hash" ] ||
   [ -z "$nat_xsh_count" ] || [ -z "$nat_xsh_digest" ] ||
   [ -z "$nat_crabc_count" ] || [ -z "$nat_crabc_digest" ]; then
    echo "baseline $base: missing required metadata (selection-xsh tests/stride/ids-sha256 or native-* count/digest)" >> "$tmp/errors"
fi

validate_diff_section() { # section name
    awk -F '\t' -v sec="$1" '
        NF != 3 { printf "baseline [%s]: malformed line %d (expected 3 tab-separated fields)\n", sec, NR; next }
        $1 == "" || $2 == "" || $3 == "" { printf "baseline [%s]: malformed line %d (empty field)\n", sec, NR; next }
        $2 != "failed" && $2 != "skipped" && $2 != "timeout" && $2 != "missing" {
            printf "baseline [%s]: malformed emulated result %s for %s\n", sec, $2, $1
        }
        $3 != "rootfs gap" && $3 != "environment" && $3 != "runner timeout" && $3 != "emulator defect" {
            printf "baseline [%s]: unknown cause class %s for %s\n", sec, $3, $1
        }
        seen[$1]++ { printf "baseline [%s]: duplicate entry for %s\n", sec, $1 }
    ' "$tmp/base.$1" >> "$tmp/errors"
}
validate_native_section() { # section name
    awk -F '\t' -v sec="$1" '
        NF != 2 { printf "baseline [%s]: malformed line %d (expected 2 tab-separated fields)\n", sec, NR; next }
        $1 == "" || $2 == "" { printf "baseline [%s]: malformed line %d (empty field)\n", sec, NR; next }
        $2 == "ok" { printf "baseline [%s]: %s is listed as non-ok but is ok\n", sec, $1 }
        seen[$1]++ { printf "baseline [%s]: duplicate entry for %s\n", sec, $1 }
    ' "$tmp/base.$1" >> "$tmp/errors"
}
validate_flaky_section() { # section name
    awk -F '\t' -v sec="$1" '
        NF != 3 { printf "baseline [%s]: malformed line %d (expected 3 tab-separated fields)\n", sec, NR; next }
        $1 == "" || $2 == "" || $3 == "" { printf "baseline [%s]: malformed line %d (empty field)\n", sec, NR; next }
        seen[$1]++ { printf "baseline [%s]: duplicate flaky entry for %s\n", sec, $1 }
    ' "$tmp/base.$1" >> "$tmp/errors"
}
validate_diff_section xsh
validate_diff_section crabc
validate_native_section native-xsh
validate_native_section native-crabc
validate_flaky_section xsh-flaky
validate_flaky_section crabc-flaky

# Changed selection: count, stride, and the selected-id manifest when present.
n_xnat=-
n_xemu=-
if [ -s "$nat/xsh.log" ]; then
    n_xnat=$(awk 'NF { print; exit }' "$nat/xsh.log" | sed -n 's/^running \([0-9][0-9]*\) tests$/\1/p')
fi
if [ -s "$emu/xsh.log" ]; then
    n_xemu=$(awk 'NF { print; exit }' "$emu/xsh.log" | sed -n 's/^running \([0-9][0-9]*\) tests$/\1/p')
fi
if [ "$n_xnat" != "$sel_tests" ] || [ "$n_xemu" != "$sel_tests" ]; then
    echo "selection changed: xsh logs have $n_xnat native / $n_xemu emulated tests, baseline pins $sel_tests" >> "$tmp/errors"
fi
if [ -n "${XSH_STRIDE:-}" ] && [ "$XSH_STRIDE" != "$sel_stride" ]; then
    echo "selection changed: XSH_STRIDE=$XSH_STRIDE but baseline pins stride=$sel_stride" >> "$tmp/errors"
fi
if [ -f "$nat/xsh-ids.json" ] || [ -f "$emu/xsh-ids.json" ]; then
    if [ ! -f "$nat/xsh-ids.json" ] || [ ! -f "$emu/xsh-ids.json" ]; then
        echo "selection changed: xsh-ids.json is present for only one side" >> "$tmp/errors"
    else
        h_nat=$(sha256sum "$nat/xsh-ids.json" | awk '{print $1}')
        h_emu=$(sha256sum "$emu/xsh-ids.json" | awk '{print $1}')
        if [ "$h_nat" != "$h_emu" ]; then
            echo "selection changed: native and emulated xsh-ids.json differ" >> "$tmp/errors"
        elif [ "$h_nat" != "$sel_hash" ]; then
            echo "selection changed: xsh selected ids sha256 $h_nat does not match baseline $sel_hash" >> "$tmp/errors"
        fi
    fi
fi

if [ -s "$tmp/errors" ]; then
    echo "### comparison errors"
    echo
    sed 's/^/- /' "$tmp/errors"
    echo
    exit 1
fi

native_check() { # suite
    s=$1
    if [ "$s" = xsh ]; then
        want_count=$nat_xsh_count want_digest=$nat_xsh_digest
    else
        want_count=$nat_crabc_count want_digest=$nat_crabc_digest
    fi
    cur_count=$(wc -l < "$tmp/$s.nat" | tr -d ' ')
    cur_digest=$(sha256sum "$tmp/$s.nat" | awk '{print $1}')
    sort "$tmp/base.native-$s" > "$tmp/base.native-$s.sorted"
    awk -F '\t' -v suite="$s" -v cur_count="$cur_count" -v want_count="$want_count" \
        -v cur_digest="$cur_digest" -v want_digest="$want_digest" '
        FILENAME == ARGV[1] { n[$1] = $2; next }
        FILENAME == ARGV[2] { bk[$1] = $2; next }
        END {
            printed = 0
            for (id in n) {
                if (n[id] != "ok" && !(id in bk)) {
                    printf "%s: native result changed: %s was ok, now %s\n", suite, id, n[id]
                    printed = 1
                } else if (n[id] != "ok" && id in bk && bk[id] != n[id]) {
                    printf "%s: native result changed: %s was %s, now %s\n", suite, id, bk[id], n[id]
                    printed = 1
                }
            }
            for (id in bk) {
                if (!(id in n)) {
                    printf "%s: native result changed: %s was %s, now missing\n", suite, id, bk[id]
                    printed = 1
                } else if (n[id] == "ok") {
                    printf "%s: native result changed: %s was %s, now ok\n", suite, id, bk[id]
                    printed = 1
                }
            }
            if (!printed && (cur_count != want_count || cur_digest != want_digest)) {
                printf "%s: native result set changed (count %d vs baseline %d, digest mismatch)\n", suite, cur_count, want_count
            }
        }
    ' "$tmp/$s.nat" "$tmp/base.native-$s.sorted" >> "$tmp/native-changes"
}
native_check xsh
native_check crabc

emu_check() { # suite
    s=$1
    awk -F '\t' -v suite="$s" -v flakyfile="$tmp/flaky-flips" '
        function norm(s) {
            if (s == "ok") return "ok"
            if (s == "FAILED") return "failed"
            if (s == "skipped" || s == "ignored") return "skipped"
            if (s == "TIMEOUT") return "timeout"
            return tolower(s)
        }
        function fail(id, msg) {
            if (id != "" && (id in done)) return
            print msg
            if (id != "") done[id] = 1
        }
        FILENAME == ARGV[1] { n[$1] = $2; next }
        FILENAME == ARGV[2] { e[$1] = $2; next }
        FILENAME == ARGV[3] { np[$1] = 1; next }
        FILENAME == ARGV[4] { ep[$1] = 1; next }
        FILENAME == ARGV[5] {
            split($0, f, "\t"); b[f[1]] = f[2]; next
        }
        FILENAME == ARGV[6] {
            split($0, f, "\t"); fl_ev[f[1]] = f[2]; fl_url[f[1]] = f[3]; next
        }
        END {
            for (id in b) all[id] = 1
            for (id in n) all[id] = 1
            for (id in e) all[id] = 1
            for (id in all) {
                ns = (id in n) ? n[id] : ""
                es = (id in e) ? norm(e[id]) : "missing"
                if (id in b) {
                    if (ns == "ok") {
                        if (es == "ok") {
                            fail(id, "baseline entry now matches native: " id " (remove it from baseline.txt)")
                        } else if (es != b[id]) {
                            fail(id, "baseline emulated result changed: " id " expected " b[id] ", got " es)
                        }
                    } else if (ns == "") {
                        fail(id, "baseline entry missing from native run: " id)
                    } else if (es == "missing" && b[id] != "missing") {
                        fail(id, "baseline emulated result changed: " id " expected " b[id] ", got missing")
                    }
                } else if (ns == "ok" && es != "ok") {
                    msg = "new emulator-only failure: " id " (emulated " es ")"
                    if (id in fl_ev) {
                        msg = msg " [known flaky: " fl_ev[id] "; " fl_url[id] "]"
                        print id "\t" es "\t" fl_ev[id] "\t" fl_url[id] >> flakyfile
                    }
                    fail(id, msg)
                } else if (es == "missing" && ns != "") {
                    fail(id, "test missing from emulation: " id " (native " norm(ns) ")")
                }
            }
            for (id in np) {
                if (!(id in ep)) {
                    if (id in b && b[id] == "missing") continue
                    fail(id, "test missing from emulation: " id)
                }
            }
            for (id in ep) {
                if (!(id in np)) fail(id, "test missing from native run: " id)
            }
            for (id in e) {
                if (!(id in np)) fail(id, "test missing from native run: " id)
            }
        }
    ' "$tmp/$s.nat" "$tmp/$s.emu" "$tmp/$s.nat.ids" "$tmp/$s.emu.ids" \
      "$tmp/base.$s" "$tmp/base.$s-flaky" >> "$tmp/emu-failures"
}
emu_check xsh
emu_check crabc

check_incomplete_crabc() { # side
    side=$1
    binf=$tmp/crabc.incomplete.$side
    [ -s "$binf" ] || return 0
    while IFS= read -r b; do
        [ -n "$b" ] || continue
        if [ "$side" = native ]; then
            echo "crabc (native): truncated or unparsable log $b: no final 'test result:' line" >> "$tmp/emu-failures"
            continue
        fi
        awk -F '\t' -v b="$b" '
            FILENAME == ARGV[1] { e[$1] = 1; next }
            index($1, b "::") == 1 && !($1 in e) { print $1 }
        ' "$tmp/crabc.emu" "$tmp/crabc.nat" > "$tmp/crabc.missing.list"
        if [ ! -s "$tmp/crabc.missing.list" ]; then
            echo "crabc (emulated): truncated or unparsable log $b: no final 'test result:' line" >> "$tmp/emu-failures"
            continue
        fi
        while IFS= read -r id; do
            res=$(awk -F '\t' -v id="$id" '$1 == id { print $2; exit }' "$tmp/base.crabc")
            if [ "$res" != "missing" ]; then
                echo "crabc (emulated): truncated or unparsable log $b: $id never reported and is not a baseline missing entry" >> "$tmp/emu-failures"
            fi
        done < "$tmp/crabc.missing.list"
    done < "$binf"
}
check_incomplete_crabc native
check_incomplete_crabc emulated

echo "### crabc"
echo
echo "| run | results |"
echo "|---|---|"
echo "| native arm64 | $(count < "$tmp/crabc.nat") |"
echo "| arm64chroot | $(count < "$tmp/crabc.emu") |"
echo
echo "Pass natively, not under arm64chroot:"
echo
echo '```'
awk -F '\t' '
    FILENAME == ARGV[1] { e[$1] = $2; next }
    $2 == "ok" && !($1 in e) { print $1 " missing"; next }
    $2 == "ok" && e[$1] != "ok" { print $1 " " e[$1] }
' "$tmp/crabc.emu" "$tmp/crabc.nat"
echo '```'
echo

echo "### xsh"
echo
echo "| run | results |"
echo "|---|---|"
echo "| native arm64 | $(count < "$tmp/xsh.nat") |"
echo "| arm64chroot | $(count < "$tmp/xsh.emu") |"
echo
echo "Pass natively, not under arm64chroot:"
echo
echo '```'
awk -F '\t' '
    FILENAME == ARGV[1] { e[$1] = $2; next }
    $2 == "ok" && !($1 in e) { print $1 " missing"; next }
    $2 == "ok" && e[$1] != "ok" { print $1 " " e[$1] }
' "$tmp/xsh.emu" "$tmp/xsh.nat"
echo '```'
echo

echo "### unsupported features reported by arm64chroot"
echo
echo '```'
cat "$emu/xsh.log" "$emu"/crabc/*.txt 2>/dev/null |
    sed -n 's/^arm64chroot: \(unsupported .*\) at pc=.*/\1/p' | sort | uniq -c | sort -rn
echo '```'
echo

status=0
if [ -s "$tmp/native-changes" ]; then
    echo "### native oracle changed"
    echo
    echo "The native arm64 run no longer matches the recorded native baseline:"
    echo
    sort -u "$tmp/native-changes" | sed 's/^/- /'
    echo
    status=1
fi
if [ -s "$tmp/emu-failures" ]; then
    echo "### emulator differs from baseline"
    echo
    sort -u "$tmp/emu-failures" | sed 's/^/- /'
    echo
    status=1
fi
if [ -s "$tmp/flaky-flips" ]; then
    echo "### known flaky tests that flipped"
    echo
    echo "| suite | test | emulated result | evidence | run |"
    echo "|---|---|---|---|---|"
    for s in xsh crabc; do
        awk -F '\t' -v suite="$s" '{ printf "| %s | %s | %s | %s | %s |\n", suite, $1, $2, $3, $4 }' "$tmp/flaky-flips"
    done
    echo
fi
rm -rf "$tmp"
trap - 0 1 2 3 15
exit "$status"
