##! Run one corpus suite in the corpus environment, natively or under arm64chroot.
##! Results go to OUT: environment.json, xsh.log with xsh-ids.json, or crabc/.

# Without an emulator the suite runs natively.
type Target = {corpus: Path, rootfs: Path, emulator: Path?, scripts: Path}
enum TestStatus: Str { Passed = "ok", Failed = "FAILED", TimedOut = "TIMEOUT", Skipped = "skipped" }
type ShardManifest = {shard: Int, shards: Int, stride: Int, tests: Int}
type ShardLog = {body: List[Str], passed: Int, failed: Int, skipped: Int}

# These sync whole filesystems: their time is the host's dirty-page backlog.
const EXCLUDED = rx"test-uu-sync\.xsh::test_uu_sync_sync_(default|fs)|gnu_misc_sync"
const XSH_TEST_TIMEOUT = "600s"
const CRABC_SECONDS = 300

pure select_ids(eligible: List[Str], stride: Int, shards: Int, shard: Int) -> Result[List[Str], Error] {
  guard stride > 0 else { fail f"xsh: stride must be positive (got {stride})" }
  guard shards > 0 else { fail f"xsh: shard count must be positive (got {shards})" }
  guard shard >= 0 and shard < shards else { fail f"xsh: shard {shard} is out of range for {shards} shards" }
  let selected = collect {
    for i in range(eligible.len()) {
      yield eligible[i] when i % stride == 0
    }
  }
  guard ! selected.is_empty() else { fail "xsh: no test ids selected" }
  if shards == 1 {
    return Ok(selected)
  }
  let part = collect {
    for i in range(selected.len()) {
      yield selected[i] when i % shards == shard
    }
  }
  guard ! part.is_empty() else { fail f"xsh: shard {shard} of {shards} selected no tests" }
  Ok(part)
}

proc write_manifest(out: Path, stride: Int, shards: Int, shard: Int, tests: Int) {
  let manifest = ShardManifest(shard: shard, shards: shards, stride: stride, tests: tests)
  fp"{out}/xsh-shard.json".write(json.encode(manifest)? + "\n")
}

proc guest(target: Target, cwd: Path, log: Path, errors: Path, command: List[Str], seconds = 0, strict = false) -> Result[Int, Error] {
  let host = fp"{target.corpus}/xsh-bin/{system.uname()?.machine}/xsh"
  let enter = fp"{target.scripts}/enter.xsh"
  let identity = unix.id()?
  let options: List[Str] = collect {
    if let emulator = target.emulator { yield f"--emulator={emulator}" }
    yield "--strict" when strict
  }
  let settings = [
    @options,
    f"{target.rootfs}",
    f"{target.corpus}",
    f"{cwd}",
    f"{seconds}",
    f"{identity.uid}",
    f"{identity.gid}",
    "--",
  ]
  log.write("")
  errors.write("")
  let done = run.status sudo unshare --mount --uts --wd=/ $host $enter -- @settings @command < /dev/null >> $log 2>> $errors
  Ok(done.shell_code()?)
}

proc environment_suite(target: Target, out: Path) {
  let probe = fp"{target.corpus}/environment.xsh"
  fp"{target.scripts}/environment.xsh".copy(to: probe, overwrite: true)
  let report = fp"{out}/environment.json"
  let errors = fp"{out}/environment.err"
  let code = guest(target, target.corpus, report, errors, [f"{target.corpus}/xsh-bin/aarch64/xsh", f"{probe}", "--", "probe", f"{target.corpus}"])?
  guard code == 0 else { fail f"environment probe exited {code}: {errors.read_text()?}" }
}

proc xsh_suite(target: Target, out: Path, stride: Int, shards: Int, shard: Int) {
  let source = fp"{target.corpus}/xsh-src"
  let host = fp"{target.corpus}/xsh-bin/{system.uname()?.machine}"
  let listed = cd (source) {
    env ({CARGO_BIN_EXE_xsh: host / "xsh", CARGO_BIN_EXE_xsht: host / "xsht"}) { run.text $host/xsht test --list-json }?
  }?
  let eligible = [id for id in json.decode(listed)?.require(List[Str])? if ! EXCLUDED.matches(id)]
  let selected = select_ids(eligible, stride, shards, shard)?
  let ids = fp"{target.corpus}/xsh-ids.json"
  ids.write(json.encode(selected)? + "\n")
  ids.copy(to: fp"{out}/xsh-ids.json", overwrite: true)
  if shards > 1 {
    write_manifest(out, stride, shards, shard, selected.len())
  }
  # Some tests skip without the checkout's scratch directory, which others make.
  fp"{source}/.work/tmp".mkdir()
  # Many tests time one applet, which the emulator has to translate first.
  let cpus = (run.text nproc).trim().parse_int()?
  let jobs = if target.emulator == null { cpus } else { (cpus + 1) / 2 }
  let log = fp"{out}/xsh.log"
  let command = [f"{target.corpus}/xsh-bin/aarch64/xsht", "test", "--jobs", f"{jobs}", "--timeout", XSH_TEST_TIMEOUT, "--exact-ids-file", f"{ids}"]
  let code = guest(target, source, log, log, command)?
  let summary = [line for line in log.read_lines()? if line.starts_with("test result:")]
  guard ! summary.is_empty() else { fail f"xsh: no result line (exit {code})" }
  print (summary.join("\n"))
}

proc crabc_suite(target: Target, out: Path) {
  let results = fp"{out}/crabc"
  results.mkdir()
  let binaries = fs.children(fp"{target.corpus}/crabc-bin")? |> map .path |> sort
  guard ! binaries.is_empty() else { fail "crabc: no test binaries" }
  let exits: List[Str] = collect {
    for binary in binaries {
      let log = fp"{results}/{binary.name()}.txt"
      let cwd = fp"{target.corpus}/crabc-src/crabc-rs"
      let code = guest(target, cwd, log, log, [f"{binary}", "--test-threads=1"], seconds: CRABC_SECONDS, strict: true)?
      yield f"{binary.name()}\t{code}\n"
    }
  }
  fp"{results}/exits.tsv".write(exits.join(""))
  print f"crabc: {binaries.len()} binaries, {[line for line in exits if ! line.ends_with("\t0\n")].len()} nonzero"
}

proc parse_shard_log(shard: Int, expected: List[Str], lines: List[Str]) -> Result[ShardLog, Error] {
  var first = -1
  var last = -1
  for i in range(lines.len()) {
    if lines[i] != "" {
      if first < 0 { first = i }
      last = i
    }
  }
  guard first >= 0 else { fail f"xsh shard {shard}: empty log" }
  let header_match = rx"^running ([0-9]+) tests$".captures(lines[first])
  guard ! header_match.is_empty() else {
    fail f"xsh shard {shard}: unparsable log: first non-empty line is not 'running N tests'"
  }
  let declared = header_match[1].parse_int()?
  guard declared == expected.len() else {
    fail f"xsh shard {shard}: header says {declared} tests, selection has {expected.len()}"
  }
  let summary_match = rx"^test result: (ok|FAILED|INCOMPLETE)\. ([0-9]+) passed; ([0-9]+) failed; ([0-9]+) skipped.*$".captures(lines[last])
  guard ! summary_match.is_empty() else {
    fail f"xsh shard {shard}: truncated or unparsable log: no final 'test result:' line"
  }
  let summary_status = summary_match[1]
  let passed = summary_match[2].parse_int()?
  let failed = summary_match[3].parse_int()?
  let skipped = summary_match[4].parse_int()?
  var expected_set: Map[Bool] = {}
  for id in expected { expected_set[id] = true }
  var seen: Map[Bool] = {}
  var body: List[Str] = []
  var ok_count = 0
  var failed_count = 0
  var skipped_count = 0
  for i in range(first + 1, last) {
    let line = lines[i]
    body += [line]
    let result_match = rx"^([^ ]*::[^ ]*) \.\.\. ([A-Za-z]*).*$".captures(line)
    continue when result_match.is_empty()
    let id = result_match[1]
    let status = result_match[2].require(TestStatus).context(f"xsh shard {shard}: unrecognized result status '{result_match[2]}' for {id}")?
    guard id in expected_set else {
      fail f"xsh shard {shard}: result for {id} is not in the shard selection"
    }
    guard id not in seen else {
      fail f"xsh shard {shard}: duplicate result for {id}"
    }
    seen[id] = true
    match status {
      Passed => ok_count += 1
      Failed => failed_count += 1
      TimedOut => failed_count += 1
      Skipped => skipped_count += 1
    }
  }
  for id in expected {
    guard id in seen else {
      fail f"xsh shard {shard}: missing result for {id}"
    }
  }
  guard ok_count == passed else {
    fail f"xsh shard {shard}: summary says {passed} passed, parsed {ok_count}"
  }
  guard failed_count == failed else {
    fail f"xsh shard {shard}: summary says {failed} failed, parsed {failed_count}"
  }
  guard skipped_count == skipped else {
    fail f"xsh shard {shard}: summary says {skipped} skipped, parsed {skipped_count}"
  }
  guard expected.len() == passed + failed + skipped else {
    fail f"xsh shard {shard}: header says {expected.len()} tests, summary total {passed + failed + skipped}"
  }
  let agrees = match summary_status {
    "FAILED" => failed > 0
    "INCOMPLETE" => failed == 0 and skipped > 0
    else => failed == 0
  }
  guard agrees else {
    fail f"xsh shard {shard}: summary status {summary_status} disagrees with {failed} failed and {skipped} skipped"
  }
  Ok(ShardLog(body: body, passed: passed, failed: failed, skipped: skipped))
}

proc merge_results(native: Path, shards_dir: Path, out: Path, shards: Int, stride: Int) {
  guard shards > 0 else { fail f"merge: shard count must be positive (got {shards})" }
  guard stride > 0 else { fail f"merge: stride must be positive (got {stride})" }
  guard shards_dir.exists()? else { fail f"merge: shard results directory is missing: {shards_dir}" }
  let native_ids_path = native / "xsh-ids.json"
  guard native_ids_path.exists()? else { fail f"merge: missing native selection {native_ids_path}" }
  let full = json.read(native_ids_path)?.require(List[Str])?
  guard ! full.is_empty() else { fail "merge: native selection is empty" }
  var full_seen: Map[Bool] = {}
  for id in full {
    guard id not in full_seen else { fail f"merge: native selection repeats {id}" }
    full_seen[id] = true
  }
  let entries = fs.children(shards_dir)?
  var dirs: Map[Path] = {}
  for entry in entries {
    guard entry.kind == "dir" else { fail f"merge: unexpected shard result entry {entry.name}" }
    let manifest_path = entry.path / "xsh-shard.json"
    guard manifest_path.exists()? else { fail f"merge: shard result {entry.name} has no xsh-shard.json" }
    let manifest = json.read(manifest_path)?.require(ShardManifest)?
    guard manifest.shards == shards else {
      fail f"merge: shard {manifest.shard} was cut for {manifest.shards} shards, expected {shards}"
    }
    guard manifest.stride == stride else {
      fail f"merge: shard {manifest.shard} has stride {manifest.stride}, expected {stride}"
    }
    guard manifest.shard >= 0 and manifest.shard < shards else {
      fail f"merge: shard index {manifest.shard} is out of range for {shards} shards"
    }
    let key = f"{manifest.shard}"
    guard key not in dirs else { fail f"merge: duplicate shard result for shard {manifest.shard}" }
    dirs[key] = entry.path
  }
  var body: List[Str] = []
  var ok_total = 0
  var failed_total = 0
  var skipped_total = 0
  for shard_index in range(shards) {
    let key = f"{shard_index}"
    guard key in dirs else { fail f"merge: missing shard result {shard_index} of {shards}" }
    let dir = dirs.get(key)?
    let manifest = json.read(dir / "xsh-shard.json")?.require(ShardManifest)?
    let ids_path = dir / "xsh-ids.json"
    guard ids_path.exists()? else { fail f"merge: shard {shard_index} has no xsh-ids.json" }
    let ids = json.read(ids_path)?.require(List[Str])?
    let expected = collect {
      for i in range(full.len()) {
        yield full[i] when i % shards == shard_index
      }
    }
    guard ! expected.is_empty() else { fail f"merge: shard {shard_index} selects no tests" }
    guard manifest.tests == expected.len() else {
      fail f"merge: shard {shard_index} manifest says {manifest.tests} tests, expected {expected.len()}"
    }
    guard ids == expected else {
      fail f"merge: shard {shard_index} selection disagrees with the full selection"
    }
    let log_path = dir / "xsh.log"
    guard log_path.exists()? else { fail f"merge: shard {shard_index} has no xsh.log" }
    let parsed = parse_shard_log(shard_index, expected, log_path.read_lines()?)?
    body += parsed.body
    ok_total += parsed.passed
    failed_total += parsed.failed
    skipped_total += parsed.skipped
  }
  let total = full.len()
  guard ok_total + failed_total + skipped_total == total else {
    fail f"merge: merged summary total {ok_total + failed_total + skipped_total} != {total}"
  }
  let status = if failed_total > 0 { "FAILED" } else { "ok" }
  var lines: List[Str] = [f"running {total} tests"]
  for line in body { lines += [line] }
  lines += [f"test result: {status}. {ok_total} passed; {failed_total} failed; {skipped_total} skipped"]
  out.mkdir(parents: true)
  fp"{out}/xsh.log".write(lines.join("\n") + "\n")
  native_ids_path.copy(to: fp"{out}/xsh-ids.json", overwrite: true)
}

proc plan(corpus: Path, rootfs: Path, emulator: Str) -> Result[Target, Error] {
  let translator: Path? = if emulator == "" { null } else { fp"{emulator}" }
  Ok(Target(corpus:, rootfs:, emulator: translator, scripts: process.script_path()?.resolve()?.parent()))
}

cli main environment(corpus: Path, out: Path, rootfs: Path, emulator = "") {
  out.mkdir()
  environment_suite(plan(corpus, rootfs, emulator)?, out)
}

cli main xsh(corpus: Path, out: Path, rootfs: Path, emulator = "", stride = 10, shards = 1, shard = 0) {
  out.mkdir()
  xsh_suite(plan(corpus, rootfs, emulator)?, out, stride, shards, shard)
}

cli main select(eligible: Path, out: Path, stride = 10, shards = 1, shard = 0) {
  let ids = json.decode(eligible.read_text()?)?.require(List[Str])?
  let selected = select_ids(ids, stride, shards, shard)?
  out.mkdir(parents: true)
  fp"{out}/xsh-ids.json".write(json.encode(selected)? + "\n")
  if shards > 1 { write_manifest(out, stride, shards, shard, selected.len()) }
}

cli main merge(native: Path, shards_dir: Path, out: Path, shards = 6, stride = 10) {
  merge_results(native, shards_dir, out, shards, stride)
}

cli main crabc(corpus: Path, out: Path, rootfs: Path, emulator = "") {
  out.mkdir()
  crabc_suite(plan(corpus, rootfs, emulator)?, out)
}
