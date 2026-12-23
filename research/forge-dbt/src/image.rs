//! Compiles a region with Forge and wraps the function in the conventions of
//! the emulator's translation cache.

use crate::emu::{Emu, Layout};
use crate::lower::{self, Exit, ExitKind, FlagKind};
use crate::region::Region;
use forge_codegen::{CodegenContext, RelocKind, RelocTarget, TargetIsa};
use forge_ir::{Function, ModuleDecls};
use forge_opt::{OptLevel, PassCtx};
use std::time::Instant;

/// The scalar passes that have something to do on a trace. The rest of the
/// pipeline looks for calls, stack slots, allocations or vectorizable loops.
const TRACE_PASSES: &[&str] = &["instcombine", "cse", "licm", "instcombine", "cse", "dce", "cfg_simplify", "fsched", "layout", "compact"];

#[derive(Copy, Clone, Debug, PartialEq, Eq)]
pub enum Tier {
    /// No optimizer and Forge's fast code generator.
    Fast,
    /// No optimizer.
    Plain,
    Trace,
    O1,
    O2,
}

impl Tier {
    pub const ALL: [Tier; 5] = [Tier::Fast, Tier::Plain, Tier::Trace, Tier::O1, Tier::O2];
}

/// A patchable exit: where the chain jump goes and which immediate names it.
#[derive(Copy, Clone, Debug)]
pub struct ChainSite {
    pub pc: u64,
    pub at: u32,
    pub id_at: u32,
}

#[derive(Clone, Debug, Default)]
pub struct Image {
    pub code: Vec<u8>,
    pub entry: u32,
    pub chains: Vec<ChainSite>,
    /// rel32 fields that jump to the cache's epilogue.
    pub epilogue: Vec<u32>,
    pub forge_bytes: u32,
}

#[derive(Copy, Clone, Debug, Default)]
pub struct Timing {
    pub lower: u64,
    pub optimize: u64,
    pub codegen: u64,
    pub link: u64,
}

impl Timing {
    pub fn total(&self) -> u64 {
        self.lower + self.optimize + self.codegen + self.link
    }
}

pub struct Compiler {
    decls: ModuleDecls,
    isa: Box<dyn TargetIsa>,
    ctx: CodegenContext,
}

const RAX: u8 = 0;
const RCX: u8 = 1;
const RDX: u8 = 2;
const RSI: u8 = 6;
const RDI: u8 = 7;
const R14: u8 = 14;
const R15: u8 = 15;
const ARGS: [u8; 4] = [RDI, RSI, RDX, RCX];

#[derive(Default)]
struct Asm(Vec<u8>);

impl Asm {
    fn rr(&mut self, w: bool, op: u8, reg: u8, rm: u8) {
        self.0.extend([0x40 | (w as u8) << 3 | (reg >> 3) << 2 | rm >> 3, op, 0xc0 | (reg & 7) << 3 | rm & 7]);
    }
    fn mem(&mut self, w: bool, op: u8, reg: u8, base: u8, disp: i32) {
        assert_ne!(base & 7, 4);
        self.0.extend([0x40 | (w as u8) << 3 | (reg >> 3) << 2 | base >> 3, op, 0x80 | (reg & 7) << 3 | base & 7]);
        self.0.extend(disp.to_le_bytes());
    }
    fn imm32(&mut self, w: bool, ext: u8, rm: u8, v: u32) {
        self.rr(w, 0x81, ext, rm);
        self.0.extend(v.to_le_bytes());
    }
    fn shift(&mut self, w: bool, ext: u8, rm: u8, n: u8) {
        self.rr(w, 0xc1, ext, rm);
        self.0.push(n);
    }
    fn mov32(&mut self, r: u8, v: u32) {
        assert!(r < 8);
        self.0.push(0xb8 + r);
        self.0.extend(v.to_le_bytes());
    }
    fn mov64(&mut self, r: u8, v: u64) {
        assert!(r < 8);
        self.0.extend([0x48, 0xb8 + r]);
        self.0.extend(v.to_le_bytes());
    }
    fn jcc(&mut self, cc: u8) -> usize {
        self.0.extend([0x0f, 0x80 | cc, 0, 0, 0, 0]);
        self.0.len()
    }
    fn here(&mut self, from: usize) {
        let rel = (self.0.len() - from) as i32;
        self.0[from - 4..from].copy_from_slice(&rel.to_le_bytes());
    }
}

impl Image {
    fn epilogue(&mut self, a: &mut Asm, id: u32) -> u32 {
        a.mov32(RAX, id);
        let id_at = a.0.len() as u32 - 4;
        a.0.extend([0xe9, 0, 0, 0, 0]);
        self.epilogue.push(a.0.len() as u32 - 4);
        id_at
    }

    /// The emitter's own sequence (recompose_from_rax), after the compare.
    fn flags(a: &mut Asm, at: &Layout, e: &Exit) {
        let Some(f) = e.flags else { return };
        let first = matches!(e.kind, ExitKind::Indirect) as usize;
        let two = f.kind != FlagKind::Logic;
        let skip = f.gated.then(|| {
            let g = ARGS[first + 1 + two as usize];
            a.rr(false, 0x85, g, g);
            a.jcc(4)
        });
        let x = ARGS[first];
        match f.kind {
            FlagKind::Sub => a.rr(f.w64, 0x39, ARGS[first + 1], x),
            FlagKind::Add => a.rr(f.w64, 0x01, ARGS[first + 1], x),
            FlagKind::Logic => a.rr(f.w64, 0x85, x, x),
        }
        a.0.extend([0x9c, 0x58]);
        a.rr(false, 0x89, RAX, RCX);
        a.shift(false, 4, RCX, 24);
        a.imm32(false, 4, RCX, 0xc000_0000);
        if two {
            for (n, bit) in [(29, 0x2000_0000), (17, 0x1000_0000)] {
                a.rr(false, 0x89, RAX, RDX);
                a.shift(false, 4, RDX, n);
                a.imm32(false, 4, RDX, bit);
                a.rr(false, 0x09, RDX, RCX);
            }
            if f.kind == FlagKind::Sub {
                a.imm32(false, 6, RCX, 0x2000_0000);
            }
        }
        a.mem(false, 0x89, RCX, R14, at.nzcv);
        if let Some(s) = skip {
            a.here(s);
        }
    }

    fn stub(&mut self, a: &mut Asm, at: &Layout, e: &Exit, framed: bool) {
        if framed {
            a.0.extend([0x48, 0x83, 0xc4, 8]);
        }
        Self::flags(a, at, e);
        if e.icount != 0 {
            a.mem(true, 0x81, 0, R14, at.icount);
            a.0.extend(e.icount.to_le_bytes());
        }
        match e.kind {
            ExitKind::Chain { pc } => {
                let site = a.0.len() as u32;
                a.mov64(RAX, pc);
                a.mem(true, 0x89, RAX, R14, at.pc);
                let id_at = self.epilogue(a, u32::MAX);
                self.chains.push(ChainSite { pc, at: site, id_at });
            }
            ExitKind::Indirect => {
                a.mem(true, 0x89, RDI, R14, at.pc);
                a.rr(true, 0x89, RDI, RCX);
                a.shift(true, 5, RCX, 2);
                a.imm32(false, 4, RCX, at.jcache_slots - 1);
                a.shift(true, 4, RCX, 4);
                a.rr(true, 0x01, R15, RCX);
                a.mem(true, 0x3b, RDI, RCX, at.jcache);
                let miss = a.jcc(5);
                a.mem(false, 0xff, 4, RCX, at.jcache + 8);
                a.here(miss);
                self.epilogue(a, u32::MAX);
            }
            ExitKind::Interpret { pc, insn } => {
                a.rr(true, 0x89, R14, RDI);
                a.mov64(RSI, pc);
                a.mov32(RDX, insn);
                a.mem(false, 0xff, 2, R15, at.helper_exec1);
                self.epilogue(a, u32::MAX);
            }
        }
    }
}

impl Compiler {
    pub fn new() -> Self {
        let triple = forge_codegen::Triple::host();
        let isa = forge_x86_64::isa_with_options(triple, Default::default(), forge_codegen::FramePointers::MayOmit);
        Compiler { decls: lower::decls(), isa, ctx: CodegenContext::new() }
    }

    fn optimize(&self, f: &mut Function, tier: Tier) {
        match tier {
            Tier::Fast | Tier::Plain => {}
            Tier::Trace => forge_opt::run_passes(TRACE_PASSES, f, &PassCtx { decls: &self.decls, level: OptLevel::O1, attrs: None }),
            Tier::O1 => forge_opt::optimize_function(f, &self.decls, OptLevel::O1),
            Tier::O2 => forge_opt::optimize_function(f, &self.decls, OptLevel::O2),
        }
    }

    pub fn print(&self, r: &Region, at: &Layout, tier: Tier) -> Result<String, String> {
        let (mut f, _) = lower::lower(r, at)?;
        self.optimize(&mut f, tier);
        Ok(forge_ir::print::function_to_string(&f, Some(&self.decls)))
    }

    pub fn compile(&mut self, r: &Region, at: &Layout, tier: Tier) -> Result<(Image, Timing), String> {
        let t0 = Instant::now();
        let (mut f, exits) = lower::lower(r, at)?;
        let t1 = Instant::now();
        self.optimize(&mut f, tier);
        let t2 = Instant::now();
        self.ctx.fast = tier == Tier::Fast;
        let c = self.isa.compile_function(&self.decls, &f, &mut self.ctx).map_err(|e| format!("{e:?}"))?;
        let t3 = Instant::now();
        let image = link(r.pc, at, &exits, &c)?;
        let t4 = Instant::now();
        let ns = |a: Instant, b: Instant| (b - a).as_nanos() as u64;
        Ok((image, Timing { lower: ns(t0, t1), optimize: ns(t1, t2), codegen: ns(t2, t3), link: ns(t3, t4) }))
    }
}

fn link(pc: u64, at: &Layout, exits: &[Exit], c: &forge_codegen::CompiledFunction) -> Result<Image, String> {
    let mut out = Image::default();
    let mut a = Asm::default();
    // The function assumes the stack a call leaves. Only a frame that holds
    // vector spills can tell.
    let framed = c.code.windows(3).any(|w| w[0] == 0x0f && matches!(w[1], 0x28 | 0x29) && w[2] & 7 == 4 && w[2] >> 6 != 3);
    a.mem(false, 0x83, 7, R15, at.interrupt);
    a.0.push(0);
    let cold = a.jcc(5);
    a.rr(true, 0x89, R14, RDI);
    a.rr(true, 0x89, R15, RSI);
    if framed {
        a.0.extend([0x48, 0x83, 0xec, 8]);
    }
    let pad = a.0.len().next_multiple_of(16) - a.0.len();
    out.entry = pad as u32;
    let mut head = Asm(vec![0x90; pad]);
    head.0.append(&mut a.0);
    let mut a = head;
    let cold = cold + pad;
    let base = a.0.len();
    a.0.extend(&c.code);
    out.forge_bytes = c.code.len() as u32;
    let mut stubs = vec![None; exits.len()];
    for r in &c.relocs {
        let RelocTarget::Func(f) = r.target else { return Err(format!("reference to {:?}", r.target)) };
        if r.kind != RelocKind::X86CallPc32 || f.0 as usize >= 5 * lower::MAX_EXITS || r.addend != 0 {
            return Err(format!("relocation {r:?}"));
        }
        let field = base + r.offset as usize;
        if a.0[field - 1] != 0xe9 && a.0[field - 2] & 0xf0 != 0x80 {
            return Err("an exit is not a tail call".into());
        }
        let i = lower::exit_index(f);
        let stub = *stubs[i].get_or_insert_with(|| {
            let s = a.0.len();
            out.stub(&mut a, at, &exits[i], framed);
            s
        });
        let rel = stub as i32 - (field as i32 + 4);
        a.0[field..field + 4].copy_from_slice(&rel.to_le_bytes());
    }
    a.here(cold);
    a.mov64(RAX, pc);
    a.mem(true, 0x89, RAX, R14, at.pc);
    out.epilogue(&mut a, u32::MAX);
    out.code = a.0;
    Ok(out)
}

impl Image {
    pub fn install(&self, emu: &Emu, pc: u64) -> *const u8 {
        let chains: Vec<[u64; 2]> = self.chains.iter().map(|c| [c.pc, c.at as u64 | (c.id_at as u64) << 32]).collect();
        emu.install(pc, &self.code, self.entry, &self.epilogue, &chains)
    }
}
