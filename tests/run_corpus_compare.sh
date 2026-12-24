#!/bin/sh
# run_corpus_compare.sh: offline tests for bench/corpus/compare.sh over small
# fixture logs. Set CORPUS_RUN_DIR to a native/chroot artifact pair, and
# XSH_STRIDE=1 for a full run, to also check the committed baseline against it.
set -eu
here=$(cd "$(dirname "$0")/.." && pwd)
compare=$here/bench/corpus/compare.sh
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' 0 1 2 3 15
fixture=$tmp/fixture
mkdir -p "$fixture/native/crabc" "$fixture/chroot/crabc"

cat > "$fixture/native/xsh.log" <<'EOF'
running 5 tests
suite/a.xsh::test_pass ... ok 1ms
suite/a.xsh::test_fail ... ok 1ms
suite/a.xsh::test_skip ... ok 1ms
suite/a.xsh::test_flaky ... ok 1ms
suite/a.xsh::test_native_fail ... FAILED 1ms
test result: FAILED. 4 passed; 1 failed; 0 skipped
EOF
cat > "$fixture/chroot/xsh.log" <<'EOF'
running 5 tests
suite/a.xsh::test_pass ... ok 1ms
suite/a.xsh::test_fail ... FAILED 1ms
suite/a.xsh::test_skip ... skipped: needs a tool 1ms
suite/a.xsh::test_flaky ... ok 1ms
suite/a.xsh::test_native_fail ... FAILED 1ms
test result: FAILED. 2 passed; 2 failed; 1 skipped
EOF
ids='["suite/a.xsh::test_pass","suite/a.xsh::test_fail","suite/a.xsh::test_skip","suite/a.xsh::test_flaky","suite/a.xsh::test_native_fail"]'
printf '%s\n' "$ids" > "$fixture/native/xsh-ids.json"
printf '%s\n' "$ids" > "$fixture/chroot/xsh-ids.json"

cat > "$fixture/native/crabc/tests_demo.rs.txt" <<'EOF'
running 2 tests
test c_pass ... ok
test c_failboth ... FAILED

test result: FAILED. 1 passed; 1 failed; 0 ignored; 0 measured; 0 filtered out; finished in 0.00s
EOF
cat > "$fixture/chroot/crabc/tests_demo.rs.txt" <<'EOF'
running 2 tests
test c_pass ... ok
test c_failboth ... FAILED

test result: FAILED. 1 passed; 1 failed; 0 ignored; 0 measured; 0 filtered out; finished in 0.00s
EOF
cat > "$fixture/native/crabc/tests_hang.rs.txt" <<'EOF'
running 2 tests
test h_pass ... ok
test h_hang ... ok

test result: ok. 2 passed; 0 failed; 0 ignored; 0 measured; 0 filtered out; finished in 0.00s
EOF
printf 'running 2 tests\ntest h_pass ... ok\ntest h_hang ... \n' > "$fixture/chroot/crabc/tests_hang.rs.txt"

hash_lines() { LC_ALL=C sort | sha256sum | awk '{print $1}'; }
xsh_digest=$(printf '%s\t%s\n' \
    'suite/a.xsh::test_fail' ok \
    'suite/a.xsh::test_flaky' ok \
    'suite/a.xsh::test_native_fail' FAILED \
    'suite/a.xsh::test_pass' ok \
    'suite/a.xsh::test_skip' ok | hash_lines)
crabc_digest=$(printf '%s\t%s\n' \
    'tests_demo.rs::c_failboth' FAILED \
    'tests_demo.rs::c_pass' ok \
    'tests_hang.rs::h_hang' ok \
    'tests_hang.rs::h_pass' ok | hash_lines)
ids_hash=$(sha256sum "$fixture/native/xsh-ids.json" | awk '{print $1}')
{
    printf '%s\n' "# test baseline"
    printf '# selection-xsh tests=5 stride=10 ids-sha256=%s\n' "$ids_hash"
    printf '# native-xsh count=5 digest=%s\n' "$xsh_digest"
    printf '# native-crabc count=4 digest=%s\n' "$crabc_digest"
    printf '\n%s\n' '[xsh]'
    printf 'suite/a.xsh::test_fail\tok\tfailed\temulator defect\treason one\n'
    printf 'suite/a.xsh::test_skip\tok\tskipped\tenvironment\treason two\n'
    printf '\n%s\n' '[crabc]'
    printf 'tests_hang.rs::h_hang\tok\tmissing\temulator defect\treason three\n'
    printf '\n%s\n' '[native-xsh]'
    printf 'suite/a.xsh::test_native_fail\tFAILED\n'
    printf '\n%s\n' '[native-crabc]'
    printf 'tests_demo.rs::c_failboth\tFAILED\n'
    printf '\n%s\n' '[xsh-flaky]'
    printf 'suite/a.xsh::test_flaky\temulated FAILED in run 1; ok in run 2\thttps://example.invalid/runs/1\n'
    printf '\n%s\n' '[crabc-flaky]'
} > "$fixture/baseline.txt"

work=$tmp/work
fresh() {
    rm -rf "$work"
    cp -R "$fixture" "$work"
}
mutate() { # file sed args...
    f=$1; shift
    sed "$@" "$f" > "$f.new"
    mv "$f.new" "$f"
}

ok=0 bad=0
run_compare() { # stride
    set +e
    CORPUS_BASELINE="$work/baseline.txt" XSH_STRIDE="$1" \
        sh "$compare" "$work/native" "$work/chroot" > "$tmp/out" 2>&1
    rc=$?
    set -e
}
pass_case() {
    name=$1; shift
    good=1
    [ "$rc" = 0 ] || good=0
    for pat in "$@"; do
        grep -Fq -- "$pat" "$tmp/out" || good=0
    done
    if [ "$good" = 1 ]; then
        ok=$((ok + 1)); echo "ok - $name"
    else
        bad=$((bad + 1)); echo "FAIL - $name (exit $rc, wanted 0 and: $*)"
        sed 's/^/  /' "$tmp/out" | head -80
    fi
}
fail_case() {
    name=$1; shift
    good=1
    [ "$rc" != 0 ] || good=0
    for pat in "$@"; do
        grep -Fq -- "$pat" "$tmp/out" || good=0
    done
    if [ "$good" = 1 ]; then
        ok=$((ok + 1)); echo "ok - $name"
    else
        bad=$((bad + 1)); echo "FAIL - $name (exit $rc, wanted: $*)"
        sed 's/^/  /' "$tmp/out" | head -80
    fi
}

fresh
run_compare 10
pass_case "clean fixture matches baseline"

fresh
mutate "$work/chroot/xsh.log" \
    -e 's/^suite\/a\.xsh::test_pass \.\.\. ok/suite\/a.xsh::test_pass ... FAILED/' \
    -e 's/2 passed; 2 failed; 1 skipped/1 passed; 3 failed; 1 skipped/'
run_compare 10
fail_case "native pass, emulated fail" \
    "native pass, emulated fail: suite/a.xsh::test_pass (native ok, emulated failed)"

fresh
mutate "$work/chroot/xsh.log" \
    -e 's/^suite\/a\.xsh::test_fail \.\.\. FAILED/suite\/a.xsh::test_fail ... ok/' \
    -e 's/2 passed; 2 failed; 1 skipped/3 passed; 1 failed; 1 skipped/'
run_compare 10
fail_case "baseline entry that now matches native" \
    "expected difference no longer differs: suite/a.xsh::test_fail (both ok"

fresh
mutate "$work/baseline.txt" \
    -e 's/^suite\/a\.xsh::test_fail\tok\tfailed\t/suite\/a.xsh::test_fail\tok\tskipped\t/'
run_compare 10
fail_case "baseline emulated result changed" \
    "expected difference changed: suite/a.xsh::test_fail expected native ok, emulated skipped; got native ok, emulated failed"

fresh
mutate "$work/chroot/xsh.log" \
    -e 's/^suite\/a\.xsh::test_native_fail \.\.\. FAILED/suite\/a.xsh::test_native_fail ... ok/' \
    -e 's/2 passed; 2 failed; 1 skipped/3 passed; 1 failed; 1 skipped/'
run_compare 10
fail_case "native fail, emulated pass" \
    "native fail, emulated pass: suite/a.xsh::test_native_fail (native failed, emulated ok)"

mutate "$work/baseline.txt" \
    -e 's/^suite\/a\.xsh::test_skip.*/&\nsuite\/a.xsh::test_native_fail\tfailed\tok\tenvironment\treason four/'
run_compare 10
pass_case "declared native fail, emulated pass" \
    "suite/a.xsh::test_native_fail (native failed, emulated ok)"

fresh
mutate "$work/chroot/xsh.log" \
    -e 's/^suite\/a\.xsh::test_native_fail \.\.\. FAILED/suite\/a.xsh::test_native_fail ... skipped: no tool/' \
    -e 's/2 passed; 2 failed; 1 skipped/2 passed; 1 failed; 2 skipped/'
run_compare 10
fail_case "test skipped on one side only" \
    "different skip set: suite/a.xsh::test_native_fail (native failed, emulated skipped)"

fresh
mutate "$work/chroot/crabc/tests_demo.rs.txt" \
    -e 's/^test c_failboth \.\.\. FAILED/test c_failboth ... sh: noise\nrunning 1 test\ntest c_nested ... FAILED\n\ntest result: FAILED. 0 passed; 1 failed; 0 ignored;\n\nok/' \
    -e 's/1 passed; 1 failed; 0 ignored; 0 measured/2 passed; 0 failed; 0 ignored; 0 measured/'
run_compare 10
fail_case "result separated from its test name by output" \
    "native fail, emulated pass: tests_demo.rs::c_failboth (native failed, emulated ok)"

fresh
mutate "$work/baseline.txt" -e 's/\tenvironment\treason two/\tunreviewed\tunreviewed/'
run_compare 10
fail_case "unreviewed difference" "unknown cause class unreviewed for suite/a.xsh::test_skip"

fresh
mutate "$work/baseline.txt" -e 's/\treason two//'
run_compare 10
fail_case "expected difference without a reason" "malformed line 2 (expected 5 tab-separated fields)"

fresh
mutate "$work/baseline.txt" -e '/^tests_hang\.rs::h_hang/d'
run_compare 10
fail_case "test missing from emulation" \
    "one side only: tests_hang.rs::h_hang (native ok, emulated missing)"

fresh
mutate "$work/chroot/xsh.log" \
    -e 's/^suite\/a\.xsh::test_pass \.\.\. ok/suite\/a.xsh::test_extra ... ok/'
run_compare 10
fail_case "test missing from native run" \
    "one side only: suite/a.xsh::test_extra (native missing, emulated ok)" \
    "one side only: suite/a.xsh::test_pass (native ok, emulated missing)"

fresh
mutate "$work/chroot/xsh.log" -e "\$d"
run_compare 10
fail_case "truncated xsh log" \
    "truncated or unparsable log" \
    "test result:"

fresh
mutate "$work/chroot/crabc/tests_demo.rs.txt" -e "\$d"
run_compare 10
fail_case "truncated crabc log" \
    "truncated or unparsable log tests_demo.rs"

fresh
: > "$work/chroot/xsh.log"
run_compare 10
fail_case "empty emulated xsh log" "empty or missing log"

fresh
: > "$work/native/xsh.log"
run_compare 10
fail_case "empty native xsh log" "empty or missing log"

fresh
mutate "$work/native/xsh.log" -e "\$d"
run_compare 10
fail_case "truncated native xsh log" \
    "truncated or unparsable log" \
    "test result:"

fresh
: > "$work/chroot/crabc/tests_demo.rs.txt"
run_compare 10
fail_case "empty crabc log" "empty log tests_demo.rs"

fresh
mutate "$work/native/xsh.log" \
    -e 's/^suite\/a\.xsh::test_pass \.\.\. ok/suite\/a.xsh::test_pass ... FAILED/' \
    -e 's/4 passed; 1 failed; 0 skipped/3 passed; 2 failed; 0 skipped/'
run_compare 10
fail_case "native result changed" \
    "### native oracle changed" \
    "native result changed: suite/a.xsh::test_pass was ok, now FAILED"

fresh
run_compare 5
fail_case "selection changed by stride" \
    "selection changed" \
    "XSH_STRIDE=5" \
    "stride=10"

fresh
printf '%s\n' '["suite/a.xsh::test_pass"]' > "$work/native/xsh-ids.json"
printf '%s\n' '["suite/a.xsh::test_pass"]' > "$work/chroot/xsh-ids.json"
run_compare 10
fail_case "selection changed by selected ids" \
    "selection changed: xsh selected ids sha256"

fresh
mutate "$work/chroot/xsh.log" \
    -e 's/^suite\/a\.xsh::test_flaky \.\.\. ok/suite\/a.xsh::test_flaky ... FAILED/' \
    -e 's/2 passed; 2 failed; 1 skipped/1 passed; 3 failed; 1 skipped/'
run_compare 10
pass_case "known flaky flip does not fail" \
    "### known flaky tests that flipped" \
    "suite/a.xsh::test_flaky" \
    "https://example.invalid/runs/1"

fresh
mutate "$work/chroot/xsh.log" \
    -e '/^suite\/a\.xsh::test_flaky /d' \
    -e 's/^running 5 tests/running 4 tests/' \
    -e 's/2 passed; 2 failed; 1 skipped/1 passed; 2 failed; 1 skipped/'
run_compare 10
fail_case "known flaky test that never reports" \
    "xsh logs have 5 native / 4 emulated tests"

# The stride picks the committed baseline: a full run has its own.
mkdir -p "$tmp/pins"
cp "$compare" "$here/bench/corpus/crabc-results.awk" "$tmp/pins/"
cp "$fixture/baseline.txt" "$tmp/pins/baseline.txt"
run_pinned() { # stride
    set +e
    CORPUS_BASELINE='' XSH_STRIDE="$1" \
        sh "$tmp/pins/compare.sh" "$work/native" "$work/chroot" > "$tmp/out" 2>&1
    rc=$?
    set -e
}
fresh
run_pinned 10
pass_case "a sample uses baseline.txt"
run_pinned 1
fail_case "a full run does not fall back to the sample's baseline" \
    "baseline missing or empty: $tmp/pins/baseline-full.txt"
sed 's/ stride=10 / stride=1 /' "$fixture/baseline.txt" > "$tmp/pins/baseline-full.txt"
run_pinned 1
pass_case "a full run uses baseline-full.txt"

if [ -n "${CORPUS_RUN_DIR:-}" ]; then
    set +e
    CORPUS_BASELINE='' XSH_STRIDE="${XSH_STRIDE:-10}" \
        sh "$compare" "$CORPUS_RUN_DIR/native" "$CORPUS_RUN_DIR/chroot" \
        > "$tmp/out" 2>&1
    rc=$?
    set -e
    pass_case "pinned baseline matches corpus run artifacts"
fi

echo "$ok passed, $bad failed"
[ "$bad" = 0 ]
