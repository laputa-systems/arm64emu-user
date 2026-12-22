#!/bin/sh
# emit-baseline.sh NATIVE CHROOT [OLD_BASELINE] [SOURCE]: print a corpus
# baseline for the two result directories, preserving reviewed cause classes
# and flaky entries from OLD_BASELINE. New discrepancy causes are classified
# from the emulated log evidence and must be reviewed. See docs/corpus.md.
set -eu
LC_ALL=C
export LC_ALL
nat=$1 emu=$2
old=${3:-}
source=${4:-}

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
dedupe() { awk -F '\t' '{ r[$1] = $2 } END { for (k in r) print k "\t" r[k] }' | sort; }
section() { # baseline-file section
    [ -n "$1" ] && [ -f "$1" ] || return 0
    awk -v want="[$2]" '
        /^#/ { next }
        /^\[/ { inside = ($0 == want); next }
        inside && NF { print }
    ' "$1"
}
meta() { # baseline-file prefix key
    [ -n "$1" ] && [ -f "$1" ] || return 0
    awk -v prefix="$2" -v key="$3" '
        index($0, "# " prefix " ") == 1 {
            for (i = 1; i <= NF; i++) {
                split($i, a, "=")
                if (a[1] == key) { print a[2]; exit }
            }
        }
    ' "$1"
}

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' 0 1 2 3 15
for s in xsh crabc; do
    if [ "$s" = xsh ]; then
        xsh "$nat" | dedupe > "$tmp/xsh.nat"
        xsh "$emu" | dedupe > "$tmp/xsh.emu"
    else
        crabc "$nat" | dedupe > "$tmp/crabc.nat"
        crabc "$emu" | dedupe > "$tmp/crabc.emu"
    fi
done

[ -s "$nat/xsh.log" ] || { echo "emit-baseline: missing $nat/xsh.log" >&2; exit 1; }
[ -s "$emu/xsh.log" ] || { echo "emit-baseline: missing $emu/xsh.log" >&2; exit 1; }
tests=$(awk 'NF { print; exit }' "$nat/xsh.log" | sed -n 's/^running \([0-9][0-9]*\) tests$/\1/p')
tests_emu=$(awk 'NF { print; exit }' "$emu/xsh.log" | sed -n 's/^running \([0-9][0-9]*\) tests$/\1/p')
[ -n "$tests" ] && [ "$tests" = "$tests_emu" ] || {
    echo "emit-baseline: native/emulated xsh logs disagree on test count" >&2; exit 1; }
old_stride=$(meta "$old" selection-xsh stride)
stride=${XSH_STRIDE:-${old_stride:-10}}
[ -f "$nat/xsh-ids.json" ] || { echo "emit-baseline: missing $nat/xsh-ids.json" >&2; exit 1; }
[ -f "$emu/xsh-ids.json" ] || { echo "emit-baseline: missing $emu/xsh-ids.json" >&2; exit 1; }
cmp -s "$nat/xsh-ids.json" "$emu/xsh-ids.json" || {
    echo "emit-baseline: native/emulated xsh-ids.json differ" >&2; exit 1; }
ids_hash=$(sha256sum "$nat/xsh-ids.json" | awk '{print $1}')

old_cause() { # section id
    [ -n "$old" ] && [ -f "$old" ] || return 0
    awk -F '\t' -v want="[$1]" -v id="$2" '
        /^#/ { next }
        /^\[/ { inside = ($0 == want); next }
        inside && $1 == id { print $3; exit }
    ' "$old"
}
block() { # log id
    awk -v id="$2" '
        $0 == "---- " id " ----" { on = 1; next }
        on && /^---- .* ----$/ { exit }
        on { print }
    ' "$1"
}
classify_xsh() { # id result
    id=$1 res=$2
    oc=$(old_cause xsh "$id")
    if [ -n "$oc" ]; then printf '%s\n' "$oc"; return 0; fi
    case $res in
    timeout) printf '%s\n' "runner timeout"; return 0 ;;
    missing) printf '%s\n' "emulator defect"; return 0 ;;
    skipped)
        reason=$(awk -v id="$id" '
            index($0, id " ... skipped:") == 1 { sub("^.*skipped: ", ""); print; exit }
        ' "$emu/xsh.log")
        case $reason in
        *perl*|*util-linux*|*strace*) printf '%s\n' "rootfs gap" ;;
        *identity*) printf '%s\n' "environment" ;;
        *Landlock*|*confinement*) printf '%s\n' "emulator defect" ;;
        *) printf '%s\n' "environment" ;;
        esac
        return 0 ;;
    failed)
        case $id in
        *test-groups.xsh::*|*test-uu-date-2.xsh::*|*test-uu-tail-1.xsh::*|\
        *test-cargo-steps.xsh::*|*test-uu-test-1.xsh::*)
            printf '%s\n' "environment"; return 0 ;;
        esac
        ev=$(block "$emu/xsh.log" "$id")
        case $ev in
        *timeout:\ process\ timed\ out*) printf '%s\n' "runner timeout" ;;
        *"executable not found"*) printf '%s\n' "rootfs gap" ;;
        *taipei*|*/sys/*|*cargo*|*flock*) printf '%s\n' "environment" ;;
        *) printf '%s\n' "emulator defect" ;;
        esac
        return 0 ;;
    *) printf '%s\n' "emulator defect" ;;
    esac
}
classify_crabc() { # id result
    oc=$(old_cause crabc "$1")
    if [ -n "$oc" ]; then printf '%s\n' "$oc"; else printf '%s\n' "emulator defect"; fi
}
diff_map() { # suite: known flaky tests stay in their own section
    s=$1
    section "$old" "$s-flaky" > "$tmp/$s.flaky"
    awk -F '\t' '
        function norm(s) {
            if (s == "ok") return "ok"
            if (s == "FAILED") return "failed"
            if (s == "skipped" || s == "ignored") return "skipped"
            if (s == "TIMEOUT") return "timeout"
            return tolower(s)
        }
        FILENAME == ARGV[1] { e[$1] = norm($2); next }
        FILENAME == ARGV[2] { flaky[$1] = 1; next }
        $2 == "ok" && !($1 in flaky) && (!($1 in e) || e[$1] != "ok") {
            print $1 "\t" (($1 in e) ? e[$1] : "missing")
        }
    ' "$tmp/$s.emu" "$tmp/$s.flaky" "$tmp/$s.nat" | sort
}

xsh_count=$(wc -l < "$tmp/xsh.nat" | tr -d ' ')
xsh_digest=$(sha256sum "$tmp/xsh.nat" | awk '{print $1}')
crabc_count=$(wc -l < "$tmp/crabc.nat" | tr -d ' ')
crabc_digest=$(sha256sum "$tmp/crabc.nat" | awk '{print $1}')
tab=$(printf '\t')

{
    echo "# arm64chroot corpus comparison baseline."
    if [ -n "$source" ]; then
        echo "# Generated by bench/corpus/emit-baseline.sh from $source."
    else
        echo "# Generated by bench/corpus/emit-baseline.sh."
    fi
    echo "# Update instructions: docs/corpus.md."
    echo "#"
    echo "# Each discrepancy entry is <test>${tab}<emulated-result>${tab}<cause>."
    echo "# Emulated results: failed, skipped, timeout, missing."
    echo "# Causes: rootfs gap, environment, runner timeout, emulator defect."
    echo "# Known flaky entries are <test>${tab}<evidence>${tab}<run-url>."
    echo "#"
    echo "# selection-xsh tests=$tests stride=$stride ids-sha256=$ids_hash"
    echo "# native-xsh count=$xsh_count digest=$xsh_digest"
    echo "# native-crabc count=$crabc_count digest=$crabc_digest"
    echo
    echo "[xsh]"
    diff_map xsh | while IFS="$tab" read -r id res; do
        printf '%s\t%s\t%s\n' "$id" "$res" "$(classify_xsh "$id" "$res")"
    done
    echo
    echo "[crabc]"
    diff_map crabc | while IFS="$tab" read -r id res; do
        printf '%s\t%s\t%s\n' "$id" "$res" "$(classify_crabc "$id" "$res")"
    done
    echo
    echo "[native-xsh]"
    awk -F '\t' '$2 != "ok"' "$tmp/xsh.nat"
    echo
    echo "[native-crabc]"
    awk -F '\t' '$2 != "ok"' "$tmp/crabc.nat"
    echo
    echo "[xsh-flaky]"
    section "$old" xsh-flaky
    echo
    echo "[crabc-flaky]"
    section "$old" crabc-flaky
} | awk 'BEGIN { blank = 0 }
    /^$/ { if (blank) next; blank = 1; print; next }
    { blank = 0; print }'
