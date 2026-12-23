##! Run one corpus suite in the corpus environment, natively or under arm64chroot.
##! Results go to OUT: environment.json, xsh.log with xsh-ids.json, or crabc/.

# Without an emulator the suite runs natively.
type Target = {corpus: Path, rootfs: Path, emulator: Path?, scripts: Path}

# These sync whole filesystems: their time is the host's dirty-page backlog.
const EXCLUDED = rx"test-uu-sync\.xsh::test_uu_sync_sync_(default|fs)|gnu_misc_sync"
const XSH_TEST_TIMEOUT = "600s"
const CRABC_SECONDS = 300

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

proc xsh_suite(target: Target, out: Path, stride: Int) {
  let source = fp"{target.corpus}/xsh-src"
  let host = fp"{target.corpus}/xsh-bin/{system.uname()?.machine}"
  let listed = cd (source) {
    env ({CARGO_BIN_EXE_xsh: host / "xsh", CARGO_BIN_EXE_xsht: host / "xsht"}) { run.text $host/xsht test --list-json }?
  }?
  let eligible = [id for id in json.decode(listed)?.require(List[Str])? if ! EXCLUDED.matches(id)]
  let selected = collect { for i in range(eligible.len()) { yield eligible[i] when i % stride == 0 } }
  guard ! selected.is_empty() else { fail "xsh: no test ids selected" }
  let ids = fp"{target.corpus}/xsh-ids.json"
  ids.write(json.encode(selected)? + "\n")
  ids.copy(to: fp"{out}/xsh-ids.json", overwrite: true)
  let jobs = run.text nproc
  let log = fp"{out}/xsh.log"
  let command = [f"{target.corpus}/xsh-bin/aarch64/xsht", "test", "--jobs", jobs.trim(), "--timeout", XSH_TEST_TIMEOUT, "--exact-ids-file", f"{ids}"]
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

proc plan(corpus: Path, rootfs: Path, emulator: Str) -> Result[Target, Error] {
  let translator: Path? = if emulator == "" { null } else { fp"{emulator}" }
  Ok(Target(corpus:, rootfs:, emulator: translator, scripts: process.script_path()?.resolve()?.parent()))
}

cli main environment(corpus: Path, out: Path, rootfs: Path, emulator = "") {
  out.mkdir()
  environment_suite(plan(corpus, rootfs, emulator)?, out)
}

cli main xsh(corpus: Path, out: Path, rootfs: Path, emulator = "", stride = 10) {
  out.mkdir()
  xsh_suite(plan(corpus, rootfs, emulator)?, out, stride)
}

cli main crabc(corpus: Path, out: Path, rootfs: Path, emulator = "") {
  out.mkdir()
  crabc_suite(plan(corpus, rootfs, emulator)?, out)
}
