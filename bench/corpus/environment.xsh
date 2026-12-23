##! Probe the environment a corpus suite runs in, and compare two probes.
##! `probe CORPUS` prints a JSON object of facts. `compare NATIVE CHROOT DECLARED`
##! fails on an undeclared difference and on a declared one that no longer differs.

const SYSCTLS = [
  "fs/protected_fifos",
  "fs/protected_hardlinks",
  "fs/protected_regular",
  "fs/protected_symlinks",
  "kernel/apparmor_restrict_unprivileged_userns",
  "kernel/pid_max",
  "kernel/yama/ptrace_scope",
  "net/ipv4/ping_group_range",
  "vm/overcommit_memory",
]
const TREE_DIGEST = """
{ find "$@" -name .git -prune -o -printf '%m %U %G %y %p %l\n'
  find "$@" -name .git -prune -o -type f -print0 | xargs -0 sha256sum
} | LC_ALL=C sort | sha256sum
"""

type Declared = {key: Str, reason: Str}
type Comparison = {rows: List[Str], problems: List[Str]}

proc text_or_error(file: Path) -> Str {
  match file.read_text() {
    Ok(text) => text.trim()
    Err(problem) => f"unreadable: {problem.message}"
  }
}

proc tree_digest(...roots: List[Str]) -> Result[Str, Error] {
  Ok((run.text sh -c $TREE_DIGEST sh @roots).fields()[0])
}

proc landlock() -> Str {
  let command = process.command_argv("/bin/true", ["true"])
  match linux.run_confined(command, read: [p"/bin", p"/usr", p"/lib"]) {
    Ok(_) => "available"
    Err(problem) => problem.message
  }
}

proc probe(corpus: Path) -> Result[Map[Str], Error] {
  let kernel = system.uname()?
  var facts: Map[Str] = {
    "kernel.release": kernel.release,
    "kernel.version": kernel.version,
    "kernel.machine": kernel.machine,
    "kernel.landlock": landlock(),
    "kernel.lsm": text_or_error(p"/sys/kernel/security/lsm"),
    hostname: kernel.nodename,
    identity: (run.text id).trim(),
    umask: (run.text sh -c umask).trim(),
    cwd: f"{fs.cwd()?}",
    "cpu.count": (run.text nproc).trim(),
    "filesystem.tmp": (run.text stat -f -c %T /tmp).trim(),
    "filesystem.corpus": (run.text stat -f -c %T $corpus).trim(),
    "files.rootfs": tree_digest("/bin", "/etc", "/home", "/lib", "/sbin", "/usr")?,
    "files.programs": tree_digest(f"{corpus}/xsh-bin/aarch64", f"{corpus}/crabc-bin")?,
    "files.sources": tree_digest(f"{corpus}/xsh-src", f"{corpus}/crabc-src")?,
  }
  let mounts = [line.fields() for line in p"/proc/self/mounts".read_lines()?]
  facts["mounts"] = [f"{row[1]}={row[2]}" for row in mounts].join(" ")
  for line in p"/proc/self/limits".lines()? {
    let row = rx"^(Max .*?)  +([^ ]+) +([^ ]+)".captures(line)
    continue when row.is_empty()
    facts[f"limit.{row[1].trim()}"] = f"{row[2]}:{row[3]}"
  }
  for line in (run.text cat /proc/self/status).lines() {
    let row = rx"^(Cap[A-Z][a-z]+|NoNewPrivs|Seccomp|SigBlk|SigIgn):\s*(.*)$".captures(line)
    continue when row.is_empty()
    facts[f"status.{row[1]}"] = row[2]
  }
  for line in p"/proc/cpuinfo".lines()? {
    let row = rx"^(Features|CPU implementer|CPU part)\s*:\s*(.*)$".captures(line)
    continue when row.is_empty()
    facts[f"cpu.{row[1]}"] = row[2]
  }
  for line in p"/proc/meminfo".lines()? {
    let row = rx"^MemTotal:\s*([0-9]+) kB$".captures(line)
    continue when row.is_empty()
    facts["memory.gib"] = f"{(row[1] as Int + 1048575) / 1048576}"
  }
  for name in SYSCTLS { facts[f"sysctl.{name}"] = text_or_error(fp"/proc/sys/{name}") }
  let namespaces = p"/proc/sys/user/max_user_namespaces".read_text()?.trim() as Int
  facts["sysctl.user/max_user_namespaces"] = if namespaces > 0 { "nonzero" } else { "0" }
  for variable in env.entries()? { facts[f"env.{variable.name as Str}"] = variable.value as Str }
  Ok(facts)
}

pure parse_declared(text: Str) -> Result[List[Declared], Error] {
  var declared: List[Declared] = []
  for line in text.lines() {
    continue when line == "" or line.starts_with("#")
    let row = line.split("\t")
    guard row.len() == 2 and row[0] != "" and row[1] != "" else { fail f"malformed declared difference: {line}" }
    guard row[0] not in [entry.key for entry in declared] else { fail f"duplicate declared difference: {row[0]}" }
    declared += [Declared(key: row[0], reason: row[1])]
  }
  Ok(declared)
}

pure differences(native: Map[Str], chroot: Map[Str], declared_text: Str) -> Result[Comparison, Error] {
  let declared = parse_declared(declared_text)?
  var rows = []
  var problems = []
  let keys = [@native.keys(), @[key for key in chroot.keys() if key not in native]] |> sort
  for key in keys {
    let left = native.get(key) ?? "(absent)"
    let right = chroot.get(key) ?? "(absent)"
    continue when left == right
    let reasons = [entry.reason for entry in declared if entry.key == key]
    if reasons.is_empty() {
      problems += [f"undeclared environment difference: {key}: native {left}, emulated {right}"]
    } else {
      rows += [f"| {key} | {left} | {right} | {reasons[0]} |"]
    }
  }
  for entry in declared {
    let left = native.get(entry.key) ?? "(absent)"
    if left == (chroot.get(entry.key) ?? "(absent)") {
      problems += [f"declared environment difference no longer differs: {entry.key} (remove it)"]
    }
  }
  Ok({rows, problems})
}

proc read_facts(file: Path) -> Result[Map[Str], Error] { Ok(json.read(file)?.require()?) }

cli main probe(corpus: Path) {
  print (json.encode(probe(corpus)?, pretty: true)?)
}

cli main compare(native: Path, chroot: Path, declared: Path) {
  let result = differences(read_facts(native)?, read_facts(chroot)?, declared.read_text()?)?
  print "### environment"
  print ""
  print "| fact | native arm64 | arm64chroot | reason |"
  print "|---|---|---|---|"
  for row in result.rows { print $row }
  print ""
  for problem in result.problems { print f"- {problem}" }
  exit 1 when ! result.problems.is_empty()
}
