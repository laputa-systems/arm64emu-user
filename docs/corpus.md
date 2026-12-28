# Corpus comparison

The `corpus` workflow runs the pinned XSH tests and the Crabc tests twice:
natively on `ubuntu-24.04-arm`, and under `arm64chroot -j` on x86_64. It then
compares the two runs in two steps, and each step fails the workflow:

- `environment.xsh compare` checks that both sides ran in the same environment;
- `compare.sh` checks that every test had the same result on both sides.

The emulated XSH selection runs in a matrix of `XSH_SHARDS` jobs, one shard
each, while the environment probe and the Crabc suite run once. A separate job
merges the shard logs into the complete emulated result and does both
comparisons. It fetches only the digest-pinned x86_64 XSH runtime with
`sh bench/corpus/fetch.sh "$CORPUS" compare`. The native and emulated guests
still receive both source trees and all four binaries.

`run.xsh xsh --shards N --shard I` takes the I'th round-robin
slice of the stride-selected ids; the unsharded invocation, its `xsh-ids.json`
and the baseline selection digest do not change. Each shard writes
`xsh-shard.json` beside its id manifest. `run.xsh merge NATIVE SHARDS OUT`
checks every shard's manifest and id slice against the full native selection
and validates each shard's log (header, summary counts, final line, one result
per selected id, no duplicates) before writing the merged `xsh.log` and
`xsh-ids.json`; a missing, truncated, duplicated or disagreeing shard fails
instead of contributing a partial log.

The emulated environment and Crabc job uploads `chroot-base-N`, where
`N` is the attempt that produced the files. The comparison reads that
attempt from the producer's job output. A producer retry can leave the
older artifact visible, and a comparison-only retry has its own attempt
number. For a timed-out test, inspect the producer's `crabc/exits.tsv`
and log before comparing the results.

A green workflow means that every known difference is written down with a
reason, not merely that the jobs ran.

A pull request and a push to `main` run a sample, every tenth XSH test. A run
that somebody starts by hand can run every test, which takes about 100 minutes:

```sh
gh workflow run corpus.yml -R laputa-systems/arm64emu-user --ref BRANCH \
    -f xsh_stride=1
```

The emulated side runs one XSH test at a time for every two CPUs, where the
native side runs one for each CPU. Many tests put a limit of a few seconds on an
applet, and the emulator has to translate the applet within it.

## One environment

The native job builds everything that both sides use, and the emulated job
downloads it:

- the Crabc test binaries, and one rootfs: a pinned Alpine arm64 image with the
  tools in `bench/corpus/rootfs-packages.sh`, each package and dependency pinned
  and taken from the fleet's Alpine repository where that serves it;
- the XSH release binaries and both source trees come from the pins in
  `bench/corpus/pins.sh` on each side.

`bench/corpus/run.xsh` starts every suite through `bench/corpus/enter.xsh`,
which sets the host name, user, groups, limits, signals, variables and working
directory. Natively it then pivots into the rootfs; otherwise it starts
arm64chroot on the same rootfs with the same bind mounts, the host's `/dev` and
`/sys` among them. Both sides also start with an empty `.work/tmp` in the XSH
checkout: some tests skip without it and others make it, so what skipped used to
depend on the order. The invoking user needs `sudo` on both sides.

`run.xsh environment` runs a probe inside each environment and records what it
sees: the kernel, identity, limits, signals, capabilities, variables, mounts,
sysctls, CPU, and a digest of every file in the rootfs, the test binaries and
the sources. `bench/corpus/environment-differences.tsv` lists each fact that
may differ, with its reason. An undeclared difference fails the comparison. So
does a listed fact that no longer differs, so the list only shrinks.

To run a suite by hand on a host with `sudo`:

```sh
sh bench/corpus/fetch.sh "$CORPUS"
sh bench/corpus/rootfs.sh unpack "$INPUTS" "$CORPUS" "$ROOTFS"
"$CORPUS/xsh-bin/$(uname -m)/xsh" bench/corpus/run.xsh -- \
    xsh "$CORPUS" out/chroot "$ROOTFS" --emulator "$PWD/arm64chroot"
```

`$INPUTS` holds the `corpus-inputs` artifact of a corpus run. Without
`--emulator` the suite runs natively, which needs an arm64 host.

## What the result comparison enforces

`bench/corpus/compare.sh NATIVE CHROOT [BASELINE]` reads both runs and a
baseline, prints the Markdown summary and exits nonzero on a difference that the
baseline does not explain. The baseline is `bench/corpus/baseline-full.txt` when
`XSH_STRIDE` is 1 and `bench/corpus/baseline.txt`, the sample's, otherwise;
`CORPUS_BASELINE` names another. It fails when:

- a test's two results differ and the baseline does not list it. The summary
  names the kind: `native pass, emulated fail`; `native fail, emulated pass`,
  since an emulator that hides a failure is as wrong as one that invents it;
  `different skip set`; `one side only`; or `different failure`, such as a
  failure on one side and a timeout on the other;
- a listed difference no longer differs (remove it: the list only shrinks), or
  either side's result is not the one listed;
- a test started on both sides and reported on neither;
- an XSH or Crabc log is empty, truncated or unparsable, including a Crabc
  binary with no final `test result:` line that is not wholly covered by
  `missing` baseline entries;
- the XSH selection changed (the pinned stride or selected-ids manifest does not
  match the baseline), or the `XSH_STRIDE` environment variable disagrees;
- the native arm64 results changed. That is reported under its own
  `native oracle changed` heading because it means the oracle moved, not that
  the emulator regressed.

Tests in the `[xsh-flaky]` and `[crabc-flaky]` sections are named with their
evidence and a run link. When one passes natively and fails or times out under
emulation, the summary lists it under `known flaky tests that flipped` and the
comparison does not fail for it. Any other difference in a flaky test still
fails. No script retries a test. A test whose result depends on the runner's
speed belongs here, not in the baseline sections, where a faster runner would
trip the ratchet. The full baseline lists more of them than the sample's: about
one XSH test in 900 has a limit of its own, often 5 seconds for one applet, that
a native run meets easily and the emulator on a hosted runner may not. Before
listing one, show that it is slow and not stuck: it has to pass on a faster host
or with its limit raised.

Two tests that fail on both sides for different reasons still count as equal.
Only the results are compared, not the messages.

`tests/run_corpus_compare.sh`, `tests/corpus_environment_test.xsh` and
`tests/corpus_shard_test.xsh` check each of these cases, the partition and the
merge refusals on small fixtures; the workflow runs them in the environment
job.

## Baseline file format

Each baseline is one file with separate XSH and Crabc sections:

- header metadata lines pin the XSH selection and native oracle:
  `# selection-xsh tests=N stride=S ids-sha256=H`,
  `# native-xsh count=N digest=H`, `# native-crabc count=N digest=H`;
- `[xsh]` and `[crabc]` list each expected difference as
  `<test>\t<native>\t<emulated>\t<cause>\t<reason>`. A result is `ok`,
  `failed`, `skipped`, `timeout` or `missing`; the cause class is
  `environment`, `runner timeout` or `emulator defect`;
- `[native-xsh]` and `[native-crabc]` list the native non-`ok` results. The
  digest covers the full sorted native result map; together they detect any
  moved oracle result;
- `[xsh-flaky]` and `[crabc-flaky]` list `<test>\t<evidence>\t<run-url>`.

## Updating the baseline

1. Download the artifacts of the corpus run for the exact commit:

   ```sh
   run=50988364101
   mkdir -p ".work/tmp/runs/$run/native" ".work/tmp/runs/$run/chroot"
   gh run download "$run" -R laputa-systems/arm64emu-user \
       -n native-results -D ".work/tmp/runs/$run/native"
   gh run download "$run" -R laputa-systems/arm64emu-user \
       -n chroot-results -D ".work/tmp/runs/$run/chroot"
   ```

2. Emit a candidate baseline, preserving reviewed causes, reasons and
   flaky entries from the current file:

   ```sh
   XSH_STRIDE=10 sh bench/corpus/emit-baseline.sh \
       ".work/tmp/runs/$run/native" ".work/tmp/runs/$run/chroot" \
       bench/corpus/baseline.txt \
       "corpus run $run (head $(git rev-parse HEAD))" \
       > .work/tmp/baseline.new
   diff -u bench/corpus/baseline.txt .work/tmp/baseline.new
   ```

   Review every changed entry. A new difference is emitted with the cause
   `unreviewed`, which `compare.sh` rejects: find the cause and write it with
   its reason.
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
   say why in the commit.

The same steps update the full baseline from a run of every test: set
`XSH_STRIDE=1` for all three scripts and use `baseline-full.txt` in place of
`baseline.txt`. The two files stay separate, and any other stride needs a
baseline of its own: `compare.sh` refuses a run whose selection is not the one
its baseline pins.
