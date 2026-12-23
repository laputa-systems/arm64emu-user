//! User instructions and cycles of single blocks, both translations run from
//! the same states that neither faults nor leaves the inline path.

use crate::check::{Bench, Rng};
use crate::emu::Emu;
use crate::image::{Compiler, Tier};
use crate::region::{Next, Program};
use std::ffi::{c_long, c_void};

unsafe extern "C" {
    fn syscall(n: c_long, ...) -> c_long;
    fn read(fd: i32, p: *mut c_void, n: usize) -> isize;
}
const PERF_EVENT_OPEN: c_long = 298;

/// User-mode counts of this thread: instructions and cycles, read together.
pub struct Counters(i32);
impl Counters {
    pub fn new() -> Self {
        let mut leader = -1;
        for config in [1u64, 0] {
            // struct perf_event_attr up to PERF_ATTR_SIZE_VER0: read_format
            // GROUP, flags exclude_kernel | exclude_hv.
            let attr: [u64; 8] = [64 << 32, config, 0, 0, 8, 1 << 5 | 1 << 6, 0, 0];
            // SAFETY: `attr` is as long as the size it declares.
            let fd = unsafe { syscall(PERF_EVENT_OPEN, attr.as_ptr(), 0, -1, leader, 0) } as i32;
            assert!(fd >= 0, "perf_event_open: {}", std::io::Error::last_os_error());
            if leader < 0 {
                leader = fd;
            }
        }
        Counters(leader)
    }
    pub fn read(&self) -> [u64; 2] {
        let mut v = [0; 3];
        // SAFETY: `v` holds the 24 bytes of a group of two.
        assert_eq!(unsafe { read(self.0, v.as_mut_ptr().cast(), 24) }, 24);
        [v[1], v[2]]
    }
}

const REPEAT: u64 = 200;

/// Instructions and cycles of one entry, the state put back each time.
fn time(emu: &Emu, bench: &Bench, c: &Counters, pc: u64, code: *const u8) -> [f64; 2] {
    let mut best = [u64::MAX; 2];
    for _ in 0..5 {
        let a = c.read();
        for _ in 0..REPEAT {
            bench.restore(emu, pc);
            // SAFETY: the caller installed `code` since the last flush.
            unsafe { emu.enter(code) };
        }
        let b = c.read();
        best = [best[0].min(b[0] - a[0]), best[1].min(b[1] - a[1])];
    }
    best.map(|v| v as f64 / REPEAT as f64)
}

pub fn blocks(emu: &mut Emu, p: &Program, n: usize) -> Result<(), String> {
    let counters = Counters::new();
    let mut bench = Bench::new(emu);
    let mut rng = Rng(0x9e37_79b9_7f4a_7c15);
    // B . + 4: what entering and leaving costs is common to both.
    let empty = 0x7000_0000;
    emu.put_code(empty, &[0x1400_0001]);
    let mut compilers: Vec<(Tier, Compiler)> = [Tier::Fast, Tier::Plain, Tier::Trace, Tier::O2].map(|t| (t, Compiler::new())).into();
    let mut sums = vec![[0f64; 4]; compilers.len()];
    let (mut base, mut weight, mut measured, mut seen, mut slow) = ([0f64; 2], 0f64, 0, 0, 0);
    for i in 0..n.min(p.blocks.len()) {
        let Some(mut r) = p.region(emu, i, 1) else { continue };
        if r.parts[0].stop.is_some() {
            continue;
        }
        seen += 1;
        r.parts[0].next = Next::Exit;
        emu.put_code(r.pc, &p.blocks[i].key.words);
        emu.flush();
        let zero = emu.translate(empty).0;
        let old = emu.translate(r.pc).0;
        bench.aim(&r);
        let whole = r.parts[0].ir.words.len() as u64;
        let found = (0..400).any(|_| {
            bench.randomize(&mut rng);
            bench.reset(emu, r.pc);
            bench.completes(emu, r.pc, emu.code(old), whole)
        });
        if !found {
            continue;
        }
        // A page crossing or a read-only page takes the helper inside the
        // emitter's block and an exit in a region: not the common case.
        let (image, _) = compilers[0].1.compile(&r, &emu.at, Tier::Fast)?;
        let code = image.install(emu, r.pc);
        if !bench.completes(emu, r.pc, code, whole) {
            slow += 1;
            continue;
        }
        let z = time(emu, &bench, &counters, empty, emu.code(zero));
        let old = time(emu, &bench, &counters, r.pc, emu.code(old));
        let w = p.blocks[i].entries as f64;
        measured += 1;
        weight += w;
        for k in 0..2 {
            base[k] += w * (old[k] - z[k]);
        }
        for ((tier, c), s) in compilers.iter_mut().zip(&mut sums) {
            let (image, cost) = c.compile(&r, &emu.at, *tier)?;
            let code = image.install(emu, r.pc);
            let new = time(emu, &bench, &counters, r.pc, code);
            for k in 0..2 {
                s[k] += w * (new[k] - z[k]);
            }
            s[2] += cost.total() as f64 / 1e3;
            s[3] += (new[1] < old[1]) as u8 as f64;
        }
    }
    println!("{measured} of {seen} blocks measured ({slow} left the inline path), weighted by entries");
    println!("existing emitter: {:.1} instructions, {:.1} cycles per entry", base[0] / weight, base[1] / weight);
    for ((t, _), s) in compilers.iter().zip(&sums) {
        println!(
            "{t:?}: {:.1} instructions ({:+.1}%), {:.1} cycles ({:+.1}%) per entry; {:.1} us compile; faster on {:.0}% of blocks",
            s[0] / weight, 100.0 * (s[0] / base[0] - 1.0), s[1] / weight, 100.0 * (s[1] / base[1] - 1.0),
            s[2] / measured as f64, 100.0 * s[3] / measured as f64
        );
        // At the 4.5 GHz the host runs under load.
        let gain = (base[1] - s[1]) / weight;
        println!("    mean break-even {:.0} entries", s[2] / measured as f64 * 4500.0 / gain);
    }
    Ok(())
}
