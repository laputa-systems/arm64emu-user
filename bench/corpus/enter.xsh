##! Enter the corpus environment and run one guest command in it.
##! Started as root in new mount and UTS namespaces by run.xsh.

const HOSTNAME = "corpus"
const GUEST_PATH = "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin"
# wheel and users, which the rootfs names.
const SUPPLEMENTARY = "10,100"
const LIMITS = [
  "--core=0:unlimited",
  "--memlock=8388608:8388608",
  "--msgqueue=819200:819200",
  "--nice=0:0",
  "--nofile=65536:65536",
  "--nproc=60000:60000",
  "--rtprio=0:0",
  "--sigpending=60000:60000",
  "--stack=8388608:unlimited",
]

proc mount_guest(rootfs: Path, corpus: Path) {
  run mount --bind $rootfs $rootfs
  let inside = fp"{rootfs}{corpus}"
  inside.mkdir()
  run mount --bind $corpus $inside
  run mount --rbind /dev f"{rootfs}/dev"
  run mount --rbind /sys f"{rootfs}/sys"
  run mount -t proc proc f"{rootfs}/proc"
  run pivot_root $rootfs f"{rootfs}/mnt"
  linux.umount(p"/mnt", lazy: true)
}

cli main(mode: Str, rootfs: Path, corpus: Path, cwd: Path, seconds: Int, uid: Int, gid: Int, emulator: Path, strict: Bool, ...command: List[Str]) {
  run hostname $HOSTNAME
  process.set_signal_action("PIPE", "default")
  let variables: Map[Str] = {
    PATH: f"{corpus}/xsh-bin/aarch64:{GUEST_PATH}",
    HOME: "/home/fleet",
    TMPDIR: "/tmp",
    CARGO_BIN_EXE_xsh: f"{corpus}/xsh-bin/aarch64/xsh",
    CARGO_BIN_EXE_xsht: f"{corpus}/xsh-bin/aarch64/xsht",
  }
  let limited = ["prlimit", @LIMITS, "setpriv", f"--reuid={uid}", f"--regid={gid}", f"--groups={gid},{SUPPLEMENTARY}", "--inh-caps=-all"]
  let bounded = if seconds == 0 { limited } else { [@limited, "timeout", "-k", "10", f"{seconds}"] }
  if mode == "native" {
    mount_guest(rootfs, corpus)
    unix.exec_env(process.command_argv("prlimit", [@bounded, @command], cwd:), variables)
  } else if mode == "chroot" {
    fp"{rootfs}{corpus}".mkdir()
    let host: Map[Str] = {PATH: GUEST_PATH}
    let settings = collect { for {key, value} in variables { yield @["-E", f"{key}={value}"] } }
    let report = if strict { ["--strict"] } else { [] }
    let translated = [f"{emulator}", "-j", @report, "-b", f"{corpus}:{corpus}", "-b", "/sys:/sys", "-w", f"{cwd}", @settings, f"{rootfs}"]
    unix.exec_env(process.command_argv("prlimit", [@bounded, @translated, @command]), host)
  } else {
    fail f"unknown mode: {mode}"
  }
}
