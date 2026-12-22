# Corpus comparison baseline

`bench/corpus/compare.sh NATIVE CHROOT [BASELINE]` compares the native arm64
corpus run with the arm64chroot run. The baseline defaults to
`bench/corpus/baseline.txt` (override with the optional third argument or
`CORPUS_BASELINE`). It prints the Markdown summary (also written to the
`corpus` workflow's step summary) and exits nonzero unless the emulated run is
accounted for by the baseline. A green corpus workflow therefore means no
unbaselined emulator-only change against native arm64, not merely that the
jobs ran.

## What the comparison enforces

The comparison exits nonzero, with the reason in the step summary, when:

- a test passes natively and does not pass under emulation, and is not in the
  matching `[xsh]` or `[crabc]` baseline section;
- a baseline entry now matches native (the ratchet: remove it);
- a baseline entry's emulated result changed (for example `failed` to
  `missing`), or it names a test missing from the native run;
- a test in the native run never reports under emulation unless a baseline
  entry records it as `missing` (or it never appears in either side, or a test
  appears only on the emulated side);
- an XSH or Crabc log is empty, truncated or unparsable, including a Crabc
  binary with no final `test result:` line that is not wholly covered by
  `missing` baseline entries;
- the XSH selection changed (the pinned stride or selected-ids manifest does not
  match the baseline), or the `XSH_STRIDE` environment variable disagrees;
- the native arm64 results changed. That is reported under its own
  `native oracle changed` heading because it means the oracle moved, not that
  the emulator regressed.

Tests in the `[xsh-flaky]` and `[crabc-flaky]` sections are named with their
evidence and a run link. When one flips, the summary lists it under `known
flaky tests that flipped` and the comparison does not fail for it. A flaky test
that never reports under emulation still fails. No script retries a test. A
test whose result depends on the runner's speed belongs here, not in the
baseline sections, where a faster runner would trip the ratchet.

## Baseline file format

`bench/corpus/baseline.txt` is one file with separate XSH and Crabc sections:

- header metadata lines pin the XSH selection and native oracle:
  `# selection-xsh tests=N stride=S ids-sha256=H`,
  `# native-xsh count=N digest=H`, `# native-crabc count=N digest=H`;
- `[xsh]` and `[crabc]` list each test that passes natively and does not pass
  under emulation as `<test>\t<emulated-result>\t<cause>`, where the emulated
  result is `failed`, `skipped`, `timeout` or `missing`, and the cause class is
  `rootfs gap`, `environment`, `runner timeout` or `emulator defect`;
- `[native-xsh]` and `[native-crabc]` list the native non-`ok` results. The
  digest covers the full sorted native result map; together they detect any
  moved oracle result;
- `[xsh-flaky]` and `[crabc-flaky]` list `<test>\t<evidence>\t<run-url>`.

The baseline committed at head `9285d0d` was generated from corpus run
[50988364101](https://github.com/laputa-systems/arm64emu-user/actions/runs/50988364101).
It pins 35 XSH and 5 Crabc differences: 29 missing-rootfs-tool gaps and 5
environment differences, 1 Landlock emulator gap, and the 5
Crabc signalfd/RT-signal emulator defects. Seven XSH tests are listed as flaky:
five flipped between run 50955269918 and runs 50981254236/50988364101, and two
fail on the runner's time limits.

## Updating the baseline

1. Download the artifacts from the passing corpus run for the exact commit:

   ```sh
   run=50988364101
   mkdir -p ".work/tmp/runs/$run/native" ".work/tmp/runs/$run/chroot"
   gh run download "$run" -R laputa-systems/arm64emu-user \
       -n native-results -D ".work/tmp/runs/$run/native"
   gh run download "$run" -R laputa-systems/arm64emu-user \
       -n chroot-results -D ".work/tmp/runs/$run/chroot"
   ```

2. Emit a candidate baseline, preserving reviewed cause classes and flaky
   entries from the current file:

   ```sh
   XSH_STRIDE=10 sh bench/corpus/emit-baseline.sh \
       ".work/tmp/runs/$run/native" ".work/tmp/runs/$run/chroot" \
       bench/corpus/baseline.txt \
       "corpus run $run (head $(git rev-parse HEAD))" \
       > .work/tmp/baseline.new
   diff -u bench/corpus/baseline.txt .work/tmp/baseline.new
   ```

   Review every changed entry. The emitter guesses a new discrepancy's cause
   from the emulated log evidence; confirm it is one of the four cause classes.
   Do not add a baseline entry for a run-to-run difference outside the known
   flake list: report it instead. Only add a flaky entry when there is evidence
   and a run link, and keep the list few. Remove entries that now pass (the
   ratchet) and entries whose cause changed.

3. Validate and install the candidate:

   ```sh
   cp .work/tmp/baseline.new bench/corpus/baseline.txt
   sh bench/corpus/compare.sh \
       ".work/tmp/runs/$run/native" ".work/tmp/runs/$run/chroot"
   CORPUS_RUN_DIR="$PWD/.work/tmp/runs/$run" sh tests/run_corpus_compare.sh
   ```

   `compare.sh` must exit 0 and print the summary; the offline fixture tests
   must pass. Update the pinned native sections only when the native oracle
   itself legitimately changes (for example a kernel or runner difference), and
   say why in the commit. A different XSH stride needs its own matching
   baseline selection; do not silently reuse the stride-10 baseline.
