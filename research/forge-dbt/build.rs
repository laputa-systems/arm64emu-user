//! Compiles the emulator (all but its main) with shim.c in place of jit.c.

use std::path::{Path, PathBuf};
use std::process::Command;

fn sources(dir: &Path) -> Vec<PathBuf> {
    let mut v: Vec<_> = std::fs::read_dir(dir).unwrap().map(|e| e.unwrap().path()).filter(|p| p.extension().is_some_and(|x| x == "c")).collect();
    v.sort();
    v
}

fn main() {
    let root = PathBuf::from(std::env::var_os("CARGO_MANIFEST_DIR").unwrap()).join("../..");
    let out = PathBuf::from(std::env::var_os("OUT_DIR").unwrap());
    let src = root.join("src");
    println!("cargo:rerun-if-changed={}", src.display());
    println!("cargo:rerun-if-changed=shim.c");
    let mut files = [src.clone(), src.join("core"), src.join("jit")].iter().flat_map(|d| sources(d)).collect::<Vec<_>>();
    files.retain(|f| !f.ends_with("jit/jit.c"));
    files.push(root.join("research/forge-dbt/shim.c"));
    let lib = out.join("libemu.a");
    let _ = std::fs::remove_file(&lib);
    let mut objects = Vec::new();
    for (i, f) in files.iter().enumerate() {
        let o = out.join(format!("{i}.o"));
        let ok = Command::new("cc")
            .args(["-O2", "-std=gnu11", "-w", "-fno-math-errno", "-D_GNU_SOURCE", "-D_FILE_OFFSET_BITS=64", "-D_TIME_BITS=64", "-DA64_TIER2"])
            .args(f.ends_with("main.c").then_some("-Dmain=emu_main"))
            .args([&src, &src.join("core"), &src.join("jit")].map(|d| format!("-I{}", d.display())))
            .arg("-c").arg(f).arg("-o").arg(&o)
            .status().expect("cc").success();
        assert!(ok, "cc failed on {}", f.display());
        objects.push(o);
    }
    assert!(Command::new("ar").arg("crs").arg(&lib).args(&objects).status().expect("ar").success());
    println!("cargo:rustc-link-search=native={}", out.display());
    println!("cargo:rustc-link-lib=static=emu");
    println!("cargo:rustc-link-lib=static=atomic");
    println!("cargo:rustc-link-search=native=/usr/lib");
    // __builtin_cpu_supports needs gcc's own runtime.
    let libgcc = Command::new("cc").arg("-print-libgcc-file-name").output().expect("cc").stdout;
    println!("cargo:rustc-link-arg-bins={}", String::from_utf8(libgcc).unwrap().trim());
}
