//! Runs regions against the interpreter from the same random states.

use crate::emu::{Emu, PAGE, READ, WRITE};
use crate::region::Region;
use std::sync::Arc;
use std::sync::atomic::{AtomicBool, AtomicU32, Ordering::Relaxed};
use std::thread::JoinHandle;
use std::time::Duration;

const ARENA: u64 = 0x10_0000_0000;
const PAGES: u64 = 16;
/// The last pages: read-only, then a hole.
const RO: u64 = PAGES - 1;

/// Input values of tests/fixtures/insnfuzz.c.
const EDGES: [u64; 26] = [
    0, 1, 2, !0, 0x8000000000000000, 0x7FFFFFFFFFFFFFFF, 0x8000000080000000, 0x7FFFFFFF7FFFFFFF,
    0x8000800080008000, 0x7FFF7FFF7FFF7FFF, 0x8080808080808080, 0x7F7F7F7F7F7F7F7F,
    0x3FF0000000000000, 0xBFF0000000000000, 0x4000000000000000, 0x3FE0000000000000,
    0x3F8000003F800000, 0xBF800000BF800000, 0x4004000040040000, 0x3F0000003F000000,
    0x3C003C003C003C00, 0xBC00BC00BC00BC00, 0x0001000200030004, 0x0000000000000101,
    0x4008000040080000, 0x0101010101010101,
];

pub struct Rng(pub u64);
impl Rng {
    pub fn next(&mut self) -> u64 {
        self.0 ^= self.0 << 13;
        self.0 ^= self.0 >> 7;
        self.0 ^= self.0 << 17;
        self.0.wrapping_mul(0x2545_f491_4f6c_dd1d)
    }
    pub fn below(&mut self, n: u64) -> u64 {
        (self.next() >> 32) % n
    }
}

pub struct Bench {
    host: *mut u8,
    memory: Vec<u8>,
    cpu: Vec<u8>,
    size: usize,
    offsets: Vec<(usize, usize)>,
    /// Immediates of the region under test, as likely comparands.
    pub constants: Vec<u64>,
}

#[derive(Default, Debug, Clone, Copy)]
pub struct Tally {
    pub runs: u64,
    pub insns: u64,
    pub faults: u64,
}

/// Bounds loops: raises the emulator's safepoint flag every millisecond until
/// it is dropped.
pub struct Ticker {
    stop: Arc<AtomicBool>,
    thread: Option<JoinHandle<()>>,
}

impl Ticker {
    pub fn new(flag: &'static AtomicU32) -> Self {
        let stop = Arc::new(AtomicBool::new(false));
        let stopped = stop.clone();
        let thread = std::thread::spawn(move || {
            while !stopped.load(Relaxed) {
                std::thread::sleep(Duration::from_millis(1));
                flag.store(1, Relaxed);
            }
        });
        Ticker { stop, thread: Some(thread) }
    }
}

impl Drop for Ticker {
    fn drop(&mut self) {
        self.stop.store(true, Relaxed);
        if let Some(t) = self.thread.take() {
            t.join().expect("the ticker does not panic");
        }
    }
}

impl Bench {
    pub fn new(emu: &mut Emu) -> Self {
        emu.map_run(ARENA, RO, READ | WRITE);
        emu.map_run(ARENA + RO * PAGE, 1, READ);
        let host = emu.host(ARENA);
        assert_eq!(emu.host(ARENA + (RO - 1) * PAGE), host.wrapping_add(((RO - 1) * PAGE) as usize));
        let at = emu.at;
        let offsets = vec![(at.x as usize, 8 * 31), (at.sp as usize, 8), (at.nzcv as usize, 4), (at.v as usize, 512), (at.tpidr as usize, 8)];
        let size = at.cpu_size as usize;
        // SAFETY: the CPU is a live C object of `size` bytes.
        let cpu = unsafe { std::slice::from_raw_parts(emu.cpu(), size) }.to_vec();
        Bench { host, memory: vec![0; ((PAGES - 1) * PAGE) as usize], cpu, size, offsets, constants: Vec::new() }
    }

    fn value(&self, r: &mut Rng) -> u64 {
        match r.below(16) {
            0..7 => {
                let a = ARENA + r.below(PAGES * PAGE);
                if r.below(4) == 0 { a } else { a & !15 }
            }
            7..9 => r.below(300),
            9 => (r.below(64) as i64 - 32) as u64,
            10 | 11 => EDGES[r.below(EDGES.len() as u64) as usize],
            12 | 13 if !self.constants.is_empty() => self.constants[r.below(self.constants.len() as u64) as usize],
            14 => r.next() as u32 as u64,
            _ => r.next(),
        }
    }

    pub fn randomize(&mut self, r: &mut Rng) {
        for i in (0..self.memory.len()).step_by(8) {
            let v = if r.below(3) == 0 { self.value(r) } else { r.next() & r.next() };
            self.memory[i..i + 8].copy_from_slice(&v.to_le_bytes());
        }
        self.registers(r);
    }

    pub fn registers(&mut self, r: &mut Rng) {
        for (at, len) in self.offsets.clone() {
            for i in (at..at + len / 8 * 8).step_by(8) {
                let v = self.value(r);
                self.cpu[i..i + 8].copy_from_slice(&v.to_le_bytes());
            }
        }
        let (sp, nzcv) = (self.offsets[1].0, self.offsets[2].0);
        let v = ARENA + PAGE + r.below((PAGES - 2) * PAGE);
        let v = if r.below(50) == 0 { v } else { v & !15 };
        self.cpu[sp..sp + 8].copy_from_slice(&v.to_le_bytes());
        self.cpu[nzcv..nzcv + 4].copy_from_slice(&((r.next() as u32) & 0xf000_0000).to_le_bytes());
    }

    pub fn reset(&self, emu: &Emu, pc: u64) {
        // SAFETY: `host` maps the writable pages, which `memory` mirrors.
        unsafe { std::ptr::copy_nonoverlapping(self.memory.as_ptr(), self.host, self.memory.len()) };
        self.restore(emu, pc);
        emu.interrupt().store(0, Relaxed);
    }

    /// Puts back the registers only: a repeated block sees its own stores.
    pub fn restore(&self, emu: &Emu, pc: u64) {
        // SAFETY: `cpu` is a copy of the emulator's CPU, of the same size.
        unsafe { std::ptr::copy_nonoverlapping(self.cpu.as_ptr(), emu.cpu(), self.size) };
        emu.set_pc(pc);
    }

    /// Whether `code` runs `insns` guest instructions without a fault, twice:
    /// the first run fills the D-TLB, the second stays inline.
    pub fn completes(&self, emu: &Emu, pc: u64, code: *const u8, insns: u64) -> bool {
        (0..2).all(|_| {
            self.restore(emu, pc);
            let before = emu.icount();
            // SAFETY: callers pass a block or region installed since the flush.
            unsafe { emu.enter(code) };
            !emu.take_fault() && emu.icount() - before == insns
        })
    }

    fn arena(&self) -> &[u8] {
        // SAFETY: `host` maps the writable pages; nothing runs guest code
        // while the slice is in use.
        unsafe { std::slice::from_raw_parts(self.host, self.memory.len()) }
    }

    fn state(&self, emu: &Emu) -> (Vec<u64>, u64) {
        // SAFETY: the CPU is a live C object of `size` bytes.
        let cpu = unsafe { std::slice::from_raw_parts(emu.cpu(), self.size) };
        let mut s = Vec::with_capacity(110);
        for &(at, len) in &self.offsets {
            for i in (at..at + len).step_by(8) {
                let n = 8.min(at + len - i);
                let mut b = [0; 8];
                b[..n].copy_from_slice(&cpu[i..i + n]);
                s.push(u64::from_le_bytes(b));
            }
        }
        (s, emu.pc())
    }

    /// One run of `code` from the prepared state, checked step for step.
    pub fn compare(&self, emu: &Emu, pc: u64, code: *const u8, t: &mut Tally) -> Result<(), String> {
        self.reset(emu, pc);
        let before = emu.icount();
        // SAFETY: callers pass a block or region installed since the flush.
        unsafe { emu.enter(code) };
        let fault = emu.take_fault();
        let n = emu.icount() - before;
        let (got, got_pc) = self.state(emu);
        let got_mem = self.arena().to_vec();
        self.reset(emu, pc);
        let clean = n - fault as u64;
        let ran = emu.interpret(clean);
        let next = fault && emu.interpret(1) == 0;
        let (want, want_pc) = self.state(emu);
        t.runs += 1;
        t.insns += n;
        t.faults += fault as u64;
        let mem = self.arena();
        if ran != clean || fault != next {
            return Err(format!("{n} insns, fault {fault}: the interpreter ran {ran}, fault {next}"));
        }
        if !fault && got_pc != want_pc {
            return Err(format!("after {n}: pc {got_pc:#x}, interpreter {want_pc:#x}"));
        }
        if let Some(i) = (0..got.len()).find(|&i| got[i] != want[i]) {
            return Err(format!("after {n}, fault {fault}: word {i} (x0..30, sp, nzcv, v) is {:#x}, interpreter {:#x}", got[i], want[i]));
        }
        if let Some(i) = (0..mem.len()).find(|&i| got_mem[i] != mem[i]) {
            return Err(format!("after {n}: memory +{i:#x} is {:#x}, interpreter {:#x}", got_mem[i], mem[i]));
        }
        Ok(())
    }

    pub fn aim(&mut self, r: &Region) {
        self.constants.clear();
        for o in r.parts.iter().flat_map(|p| &p.ir.ops) {
            if o.imm != 0 && self.constants.len() < 64 {
                self.constants.extend([o.imm, o.imm.wrapping_neg()]);
            }
        }
    }
}
