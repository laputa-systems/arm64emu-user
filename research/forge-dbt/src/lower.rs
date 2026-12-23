//! Lowers a region of the emulator's linear IR to one Forge function.
//!
//! The function is `fn(cpu, env)`. It keeps guest registers and flags in SSA
//! values and writes them back only where it leaves, by a tail call to an
//! imported symbol per exit; image.rs supplies those as stubs. A memory
//! access that misses the inline D-TLB probe leaves too, with the state of the
//! start of its instruction, which the stub gives to the interpreter.

use crate::emu::{IrOp, Layout, Op, VClass};
use crate::region::{Next, Region};
use forge_ir::builder::{FunctionBuilder, SsaState};
use forge_ir::*;

pub const MAX_EXITS: usize = 512;
const ZERO: u8 = 35;
const SP: usize = 31;
/// Widest range of offsets from one base that shares a probe.
const SPAN: i64 = 128;
const LOOKAHEAD: usize = 48;
/// A side exit taken less often than this is laid out as cold.
const COLD: f64 = 0.15;

pub fn supported(o: &IrOp) -> bool {
    match o.op() {
        Op::CALL1 | Op::ATOMIC | Op::CPUST | Op::ADC | Op::ADCS | Op::SBC | Op::SBCS => false,
        Op::VOP => {
            let insn = o.imm as u32;
            match o.vclass() {
                VClass::FMOVG | VClass::MOVI | VClass::FMOVI | VClass::BITW | VClass::ADDSUB | VClass::CM3 | VClass::COPY => true,
                VClass::F1 => (insn >> 15) & 0x3f == 0,
                _ => false,
            }
        }
        _ => true,
    }
}

#[derive(Copy, Clone, Debug, PartialEq, Eq)]
pub enum FlagKind {
    Add,
    Sub,
    Logic,
}

/// What a stub has to do to the guest flags, from its operands.
#[derive(Copy, Clone, Debug, PartialEq, Eq)]
pub struct FlagArgs {
    pub kind: FlagKind,
    pub w64: bool,
    /// Another argument says whether the flags in memory are already current.
    pub gated: bool,
}

#[derive(Copy, Clone, Debug, PartialEq, Eq)]
pub enum ExitKind {
    Chain { pc: u64 },
    /// The first argument is the target.
    Indirect,
    /// Interpret one instruction, then dispatch.
    Interpret { pc: u64, insn: u32 },
}

/// One way out. The arguments are, in order: the target of an indirect exit,
/// the flag operands (one for `Logic`, else two), and the gate.
#[derive(Copy, Clone, Debug)]
pub struct Exit {
    pub kind: ExitKind,
    pub flags: Option<FlagArgs>,
    /// Guest instructions completed since the count was last stored.
    pub icount: u32,
}

#[derive(Copy, Clone)]
enum Flags {
    /// `CPU.nzcv` is current.
    Mem,
    Lazy { kind: FlagKind, w64: bool, a: Value, b: Value, gate: Option<Value> },
    Packed { v: Value, dirty: bool },
    /// `if c { a - b or a + b } else { imm }`
    Cond { c: Value, kind: FlagKind, w64: bool, a: Value, b: Value, imm: u32 },
}

#[derive(Clone)]
struct State {
    x: [Option<Value>; 35],
    v: [Option<Value>; 32],
    dirty: u32,
    vdirty: u32,
    flags: Flags,
}

struct Probe {
    base: Option<Value>,
    lo: i64,
    hi: i64,
    write: bool,
    host: Value,
}

struct Lower<'a, 'f> {
    b: FunctionBuilder<'f>,
    at: &'a Layout,
    r: &'a Region,
    cpu: Value,
    env: Value,
    dtlb: Option<Value>,
    s: State,
    exits: Vec<Exit>,
    probes: Vec<Probe>,
    sp_checked: Vec<(Option<Value>, i64)>,
    icount: u32,
    guest: MemFlags,
}

/// The declarations every region is compiled against: exit symbols by number
/// of arguments and exit index. They are local so that Forge jumps to them
/// directly and not through a global offset table.
pub fn decls() -> ModuleDecls {
    let mut d = ModuleDecls::default();
    for arity in 0..=4 {
        for i in 0..MAX_EXITS {
            d.declare_func(&format!("exit{arity}_{i}"), Signature::new(&vec![Type::I64; arity], &[]), Linkage::Local);
        }
    }
    d
}

pub fn exit_index(f: FuncId) -> usize {
    f.0 as usize % MAX_EXITS
}

const STATE: MemFlags = MemFlags(MemFlags::NOTRAP.0 | MemFlags::ALIGNED.0 | MemFlags::READONLY.0);

fn dec(b: &FunctionBuilder, v: Value) -> (Option<Value>, i64) {
    match b.func.value_inst_data(v) {
        Some(&InstData::Iconst { imm, .. }) => (None, imm),
        Some(&InstData::Binary { op: BinaryOp::Iadd, args }) => match b.func.iconst_value(args[1]) {
            Some(c) => {
                let (base, off) = dec(b, args[0]);
                (base, off.wrapping_add(c))
            }
            None => (Some(v), 0),
        },
        _ => (Some(v), 0),
    }
}

pub fn lower(r: &Region, at: &Layout) -> Result<(Function, Vec<Exit>), String> {
    let mut func = Function::new("region", Signature::new(&[Type::I64, Type::I64], &[]));
    let mut ssa = SsaState::default();
    let mut b = FunctionBuilder::new(&mut func, &mut ssa);
    let entry = b.create_block();
    let cpu = b.append_block_param(entry, Type::I64);
    let env = b.append_block_param(entry, Type::I64);
    b.switch_to_block(entry);
    let guest = if r.loops() { MemFlags::VOLATILE } else { MemFlags::default() };
    let s = State { x: [None; 35], v: [None; 32], dirty: 0, vdirty: 0, flags: Flags::Mem };
    let mut l = Lower { b, at, r, cpu, env, dtlb: None, s, exits: Vec::new(), probes: Vec::new(), sp_checked: Vec::new(), icount: 0, guest };
    l.run()?;
    let exits = std::mem::take(&mut l.exits);
    l.b.finalize();
    Ok((func, exits))
}

struct Used {
    read: u64,
    written: u64,
    vread: u32,
    vwritten: u32,
    flags_first: bool,
    flags_last: Option<(Op, bool)>,
}

/// Registers an op reads and writes, as masks over vregs and V registers.
fn uses(o: &IrOp) -> (u64, u64, u32, u32) {
    let bit = |r: u8| if r < 32 { 1u64 << r } else { 0 };
    let d = o.aux;
    match o.op() {
        Op::LD => (bit(o.a), bit(o.dst), 0, 0),
        Op::ST => (bit(o.a) | bit(o.b), 0, 0, 0),
        Op::LDV => (bit(o.a), 0, 0, 1 << (d & 31)),
        Op::STV => (bit(o.a), 0, 1 << (d & 31), 0),
        Op::VOP => {
            let i = o.imm as u32;
            let (rd, rn, rm) = (1u32 << (i & 31), 1u32 << (i >> 5 & 31), 1u32 << (i >> 16 & 31));
            match o.vclass() {
                VClass::MOVI | VClass::FMOVI => (0, 0, 1 << (d >> 8 & 31), 1 << (d >> 8 & 31)),
                VClass::FMOVG if i >> 16 & 7 == 6 => (0, bit(o.dst), rn, 0),
                VClass::FMOVG => (bit(o.a), 0, rd, rd),
                VClass::COPY if i >> 29 & 1 == 0 && matches!(i >> 11 & 15, 5 | 7) => (0, bit(o.dst), rn, 0),
                VClass::COPY => (bit(o.a), 0, rd | rn, rd),
                VClass::F1 => (0, 0, rn, rd),
                _ => (0, 0, rd | rn | rm, rd),
            }
        }
        Op::JMP | Op::BCOND | Op::FENCE | Op::NOP => (0, 0, 0, 0),
        Op::MOVI | Op::CPULD => (0, bit(o.dst), 0, 0),
        Op::MADD | Op::MSUB | Op::SMADDL | Op::SMSUBL | Op::UMADDL | Op::UMSUBL => (bit(o.a) | bit(o.b) | bit(o.cc), bit(o.dst), 0, 0),
        Op::CBZ | Op::CBNZ | Op::TBZ | Op::TBNZ | Op::JMPIND | Op::SPCHK => (bit(o.a), 0, 0, 0),
        Op::CCMPR | Op::CCMNR => (bit(o.a) | bit(o.b), 0, 0, 0),
        Op::CCMPI | Op::CCMNI => (bit(o.a), 0, 0, 0),
        Op::ADD | Op::ADDS | Op::SUB | Op::SUBS | Op::AND | Op::ANDS | Op::BIC | Op::BICS | Op::ORR | Op::ORN | Op::EOR | Op::EON
        | Op::LSLV | Op::LSRV | Op::ASRV | Op::RORV | Op::EXTR | Op::SMULH | Op::UMULH | Op::UDIV | Op::SDIV
        | Op::CSEL | Op::CSINC | Op::CSINV | Op::CSNEG => (bit(o.a) | bit(o.b), bit(o.dst), 0, 0),
        _ => (bit(o.a), bit(o.dst), 0, 0),
    }
}

fn reads_flags(op: Op) -> bool {
    matches!(op, Op::BCOND | Op::CSEL | Op::CSINC | Op::CSINV | Op::CSNEG | Op::CCMPR | Op::CCMNR | Op::CCMPI | Op::CCMNI)
}
fn writes_flags(op: Op) -> bool {
    matches!(op, Op::ADDS | Op::SUBS | Op::ANDS | Op::BICS | Op::ADDIS | Op::SUBIS | Op::ANDIS | Op::CCMPR | Op::CCMNR | Op::CCMPI | Op::CCMNI)
}

fn flag_kind(op: Op) -> Option<FlagKind> {
    match op {
        Op::ADDS | Op::ADDIS => Some(FlagKind::Add),
        Op::SUBS | Op::SUBIS => Some(FlagKind::Sub),
        Op::ANDS | Op::BICS | Op::ANDIS => Some(FlagKind::Logic),
        _ => None,
    }
}

const N: u32 = 1 << 31;
const Z: u32 = 1 << 30;
const C: u32 = 1 << 29;
const V: u32 = 1 << 28;

fn holds(cc: u8, f: u32) -> bool {
    let (n, z, c, v) = (f & N != 0, f & Z != 0, f & C != 0, f & V != 0);
    let base = match cc >> 1 {
        0 => z,
        1 => c,
        2 => n,
        3 => v,
        4 => c && !z,
        5 => n == v,
        6 => n == v && !z,
        _ => return true,
    };
    base != (cc & 1 == 1)
}

impl Lower<'_, '_> {
    fn i64(&mut self, v: i64) -> Value {
        self.b.iconst(Type::I64, v)
    }
    fn bin(&mut self, op: BinaryOp, a: Value, b: Value) -> Value {
        self.b.binary(op, a, b)
    }

    fn get(&mut self, r: u8) -> Value {
        if r == ZERO {
            return self.i64(0);
        }
        if let Some(v) = self.s.x[r as usize] {
            return v;
        }
        let v = self.load_x(r as usize);
        self.s.x[r as usize] = Some(v);
        v
    }
    fn load_x(&mut self, r: usize) -> Value {
        assert!(r <= SP, "temporary {r} read before it is written");
        let off = if r == SP { self.at.sp } else { self.at.x + 8 * r as i32 };
        self.b.load(Type::I64, STATE, self.cpu, off)
    }
    fn set(&mut self, r: u8, v: Value) {
        if r != ZERO {
            self.s.x[r as usize] = Some(v);
            if r < 32 {
                self.s.dirty |= 1 << r;
            }
        }
    }
    fn getv(&mut self, r: usize) -> Value {
        if let Some(v) = self.s.v[r] {
            return v;
        }
        let v = self.b.load(Type::V128, STATE, self.cpu, self.at.v + 16 * r as i32);
        self.s.v[r] = Some(v);
        v
    }
    fn setv(&mut self, r: usize, v: Value) {
        self.s.v[r] = Some(v);
        self.s.vdirty |= 1 << r;
    }
    fn narrow(&mut self, v: Value, w: bool) -> Value {
        if w { v } else { self.b.int_cast(v, Type::I32, false) }
    }
    fn wide(&mut self, v: Value) -> Value {
        self.b.int_cast(v, Type::I64, false)
    }
    fn imm(&mut self, v: u64, w: bool) -> Value {
        if w { self.b.iconst(Type::I64, v as i64) } else { self.b.iconst(Type::I32, v as u32 as i64) }
    }

    // ------------------------------------------------------------- flags

    fn eval_lazy(&mut self, kind: FlagKind, w: bool, a: Value, b: Value, cc: u8) -> Value {
        let a = self.narrow(a, w);
        let inv = cc & 1 == 1;
        let base = cc >> 1;
        let icc = |x: IntCC| if inv { x.inverse() } else { x };
        match kind {
            FlagKind::Sub => {
                let b = self.narrow(b, w);
                let c = match base {
                    0 => IntCC::Eq,
                    1 => IntCC::Uge,
                    4 => IntCC::Ugt,
                    5 => IntCC::Sge,
                    6 => IntCC::Sgt,
                    2 => {
                        let r = self.b.isub(a, b);
                        return self.b.icmp_imm(icc(IntCC::Slt), r, 0);
                    }
                    _ => {
                        let (_, o) = self.b.overflow(OverflowOp::Ssub, a, b);
                        return self.b.icmp_imm(icc(IntCC::Ne), o, 0);
                    }
                };
                self.b.icmp(icc(c), a, b)
            }
            FlagKind::Add => {
                let b = self.narrow(b, w);
                let r = self.b.iadd(a, b);
                match base {
                    0 => self.b.icmp_imm(icc(IntCC::Eq), r, 0),
                    1 => self.b.icmp(icc(IntCC::Ult), r, a),
                    2 => self.b.icmp_imm(icc(IntCC::Slt), r, 0),
                    3 => {
                        let (_, o) = self.b.overflow(OverflowOp::Sadd, a, b);
                        self.b.icmp_imm(icc(IntCC::Ne), o, 0)
                    }
                    _ => {
                        let p = self.pack_lazy(kind, w, a, b);
                        self.eval_packed(p, cc)
                    }
                }
            }
            FlagKind::Logic => match base {
                0 => self.b.icmp_imm(icc(IntCC::Eq), a, 0),
                2 => self.b.icmp_imm(icc(IntCC::Slt), a, 0),
                5 => self.b.icmp_imm(icc(IntCC::Sge), a, 0),
                6 => self.b.icmp_imm(icc(IntCC::Sgt), a, 0),
                _ => self.b.iconst(Type::I8, inv as i64),
            },
        }
    }

    fn eval_packed(&mut self, p: Value, cc: u8) -> Value {
        let inv = cc & 1 == 1;
        let icc = |x: IntCC| if inv { x.inverse() } else { x };
        let bit = match cc >> 1 {
            0 => Z,
            1 => C,
            2 => N,
            3 => V,
            4 => {
                let m = self.b.iconst(Type::I32, (C | Z) as i64);
                let x = self.b.band(p, m);
                return self.b.icmp_imm(icc(IntCC::Eq), x, C as i64);
            }
            ge => {
                let s = self.b.iconst(Type::I32, 3);
                let v = self.b.ishl(p, s);
                let x = self.b.bxor(p, v);
                let m = self.b.iconst(Type::I32, N as i64);
                let mut x = self.b.band(x, m);
                if ge == 6 {
                    let m = self.b.iconst(Type::I32, Z as i64);
                    let z = self.b.band(p, m);
                    x = self.b.bor(x, z);
                }
                return self.b.icmp_imm(icc(IntCC::Eq), x, 0);
            }
        };
        let m = self.b.iconst(Type::I32, bit as i64);
        let x = self.b.band(p, m);
        self.b.icmp_imm(icc(IntCC::Ne), x, 0)
    }

    /// The operands are already narrowed to the width of the operation.
    fn pack_lazy(&mut self, kind: FlagKind, w: bool, a: Value, b: Value) -> Value {
        let (r, c, v) = match kind {
            FlagKind::Sub => {
                let (r, v) = self.b.overflow(OverflowOp::Ssub, a, b);
                (r, Some(self.b.icmp(IntCC::Uge, a, b)), Some(v))
            }
            FlagKind::Add => {
                let (r, v) = self.b.overflow(OverflowOp::Sadd, a, b);
                (r, Some(self.b.icmp(IntCC::Ult, r, a)), Some(v))
            }
            FlagKind::Logic => (a, None, None),
        };
        let n = self.b.icmp_imm(IntCC::Slt, r, 0);
        let z = self.b.icmp_imm(IntCC::Eq, r, 0);
        let _ = w;
        let mut out = self.b.iconst(Type::I32, 0);
        for (f, sh) in [(Some(n), 31), (Some(z), 30), (c, 29), (v, 28)] {
            let Some(f) = f else { continue };
            let f = self.b.int_cast(f, Type::I32, false);
            let sh = self.b.iconst(Type::I32, sh);
            let f = self.b.ishl(f, sh);
            out = self.b.bor(out, f);
        }
        out
    }

    fn pack(&mut self, f: Flags) -> Value {
        match f {
            Flags::Mem => self.b.load(Type::I32, STATE, self.cpu, self.at.nzcv),
            Flags::Packed { v, .. } => v,
            Flags::Lazy { kind, w64, a, b, gate } => {
                assert!(gate.is_none(), "gated flags are never read in the region");
                let (a, b) = (self.narrow(a, w64), self.narrow(b, w64));
                self.pack_lazy(kind, w64, a, b)
            }
            Flags::Cond { c, kind, w64, a, b, imm } => {
                let (a, b) = (self.narrow(a, w64), self.narrow(b, w64));
                let t = self.pack_lazy(kind, w64, a, b);
                let e = self.b.iconst(Type::I32, imm as i64);
                self.b.select(c, t, e)
            }
        }
    }

    fn cond(&mut self, cc: u8) -> Value {
        if cc >= 14 {
            return self.b.iconst(Type::I8, 1);
        }
        match self.s.flags {
            Flags::Lazy { kind, w64, a, b, gate: None } => self.eval_lazy(kind, w64, a, b, cc),
            Flags::Cond { c, kind, w64, a, b, imm } => {
                let t = self.eval_lazy(kind, w64, a, b, cc);
                if holds(cc, imm) {
                    let one = self.b.iconst(Type::I8, 1);
                    let nc = self.b.bxor(c, one);
                    self.b.bor(t, nc)
                } else {
                    self.b.band(t, c)
                }
            }
            f => {
                let p = self.pack(f);
                if let Flags::Mem = f {
                    self.s.flags = Flags::Packed { v: p, dirty: false };
                }
                self.eval_packed(p, cc)
            }
        }
    }

    // ------------------------------------------------------------- exits

    /// Fills the current block with the way out from `s`.
    fn leave(&mut self, s: &State, kind: ExitKind, target: Option<Value>, icount: u32) -> Result<(), String> {
        for r in 0..32 {
            if s.dirty >> r & 1 == 1 {
                let off = if r == SP { self.at.sp } else { self.at.x + 8 * r as i32 };
                self.b.store(MemFlags::trusted(), s.x[r].unwrap(), self.cpu, off);
            }
        }
        for r in 0..32 {
            if s.vdirty >> r & 1 == 1 {
                self.b.store(MemFlags::trusted(), s.v[r].unwrap(), self.cpu, self.at.v + 16 * r as i32);
            }
        }
        let mut args: Vec<Value> = target.into_iter().collect();
        let flags = match s.flags {
            Flags::Mem | Flags::Packed { dirty: false, .. } => None,
            Flags::Lazy { kind, w64, a, b, gate } => {
                args.push(a);
                if kind != FlagKind::Logic {
                    args.push(b);
                }
                args.extend(gate);
                Some(FlagArgs { kind, w64, gated: gate.is_some() })
            }
            f => {
                let p = self.pack(f);
                self.b.store(MemFlags::trusted(), p, self.cpu, self.at.nzcv);
                None
            }
        };
        let i = self.exits.len();
        if i == MAX_EXITS {
            return Err("too many exits".into());
        }
        self.b.call(FuncId((args.len() * MAX_EXITS + i) as u32), &args, &[]);
        self.b.ret(&[]);
        self.exits.push(Exit { kind, flags, icount });
        Ok(())
    }

    /// Leaves for `kind` when `cond` is `when`, and goes on otherwise.
    fn side_exit(&mut self, cond: Value, when: bool, s: &State, kind: ExitKind, icount: u32, cold: bool) -> Result<(), String> {
        let out = self.b.create_block();
        let on = self.b.create_block();
        if when {
            self.b.brif(cond, out, &[], on, &[]);
        } else {
            self.b.brif(cond, on, &[], out, &[]);
        }
        if cold {
            self.b.set_cold(out);
        }
        self.b.switch_to_block(out);
        self.leave(s, kind, None, icount)?;
        self.b.switch_to_block(on);
        Ok(())
    }

    // ------------------------------------------------------------ memory

    /// Offsets from the same base that accesses after op `i` of part `p` use.
    fn widen(&self, p: usize, i: usize, base: Option<Value>, lo: &mut i64, hi: &mut i64, write: &mut bool) {
        let mut m: [Option<(Option<Value>, i64)>; 36] = [None; 36];
        for (r, v) in self.s.x.iter().enumerate() {
            m[r] = v.map(|v| dec(&self.b, v));
        }
        m[ZERO as usize] = Some((None, 0));
        let mut left = LOOKAHEAD;
        for (q, part) in self.r.parts.iter().enumerate().skip(p) {
            for (j, o) in part.ir.ops.iter().enumerate() {
                if q == p && j < i {
                    continue;
                }
                if left == 0 || part.stop.is_some_and(|s| part.ir.insn_of[j] as usize >= s) {
                    return;
                }
                left -= 1;
                let size = match o.op() {
                    Op::LD | Op::ST => 1 << o.cc,
                    Op::LDV | Op::STV => 1 << (o.aux >> 9 & 7),
                    _ => 0,
                };
                let store = matches!(o.op(), Op::ST | Op::STV);
                if size > 0
                    && (!store || q == p || *write)
                    && let Some((b, off)) = m[o.a as usize]
                {
                    let off = off.wrapping_add(o.imm as i64);
                    if b == base && off.min(*lo) >= hi.wrapping_sub(SPAN) && (off + size).max(*hi) <= lo.wrapping_add(SPAN) {
                        *lo = off.min(*lo);
                        *hi = (off + size).max(*hi);
                        *write |= store;
                    }
                }
                let new = match o.op() {
                    Op::MOVI => Some((None, o.imm as i64)),
                    Op::MOV if o.w == 1 => m[o.a as usize],
                    Op::ADDI | Op::ADDIS if o.w == 1 => m[o.a as usize].map(|(b, k)| (b, k.wrapping_add(o.imm as i64))),
                    Op::SUBI | Op::SUBIS if o.w == 1 => m[o.a as usize].map(|(b, k)| (b, k.wrapping_sub(o.imm as i64))),
                    _ => None,
                };
                let (_, written, _, _) = uses(o);
                if (written != 0 || (32..35).contains(&o.dst)) && (o.dst as usize) < 35 {
                    m[o.dst as usize] = new;
                }
            }
        }
    }

    /// Host address of `x[a] + imm`, checked for `size` bytes.
    fn address(&mut self, p: usize, i: usize, o: &IrOp, size: i64, write: bool, miss: &(State, u32, ExitKind)) -> Result<(Value, i32), String> {
        let v = self.get(o.a);
        let (base, off) = dec(&self.b, v);
        let off = off.wrapping_add(o.imm as i64);
        if let Some(h) = self.probes.iter().find(|h| h.base == base && h.lo <= off && off + size <= h.hi && (h.write || !write)) {
            return Ok((h.host, (off - h.lo) as i32));
        }
        let (mut lo, mut hi, mut need) = (off, off + size, write);
        self.widen(p, i, base, &mut lo, &mut hi, &mut need);
        let va = match base {
            Some(b) => self.b.iadd_imm(b, lo),
            None => self.i64(lo),
        };
        let last = self.b.iadd_imm(va, hi - lo - 1);
        let twelve = self.i64(12);
        let page = self.b.ushr(last, twelve);
        let eight = self.i64(8);
        let ix = self.b.ushr(va, eight);
        let ix = self.b.band_imm(ix, 1023 << 4);
        let dtlb = self.dtlb.unwrap();
        let ent = self.b.iadd(dtlb, ix);
        let tag = self.b.load(Type::I64, STATE, ent, 0);
        let hit = self.b.icmp(IntCC::Eq, tag, page);
        let (s, n, kind) = (&miss.0, miss.1, miss.2);
        self.side_exit(hit, false, s, kind, n, true)?;
        let pte = self.b.load(Type::I64, STATE, ent, 8);
        let perm = self.b.band_imm(pte, if need { 2 } else { 1 });
        let ok = self.b.icmp_imm(IntCC::Ne, perm, 0);
        self.side_exit(ok, false, s, kind, n, true)?;
        let frame = self.b.band_imm(pte, !7);
        let in_page = self.b.band_imm(va, 0xfff);
        let host = self.b.iadd(frame, in_page);
        self.probes.push(Probe { base, lo, hi, write: need, host });
        Ok((host, (off - lo) as i32))
    }

    // --------------------------------------------------------------- ops

    fn vop(&mut self, o: &IrOp) {
        let i = o.imm as u32;
        let (rd, rn, rm) = ((i & 31) as usize, (i >> 5 & 31) as usize, (i >> 16 & 31) as usize);
        let q = i >> 30 & 1 == 1;
        let u = i >> 29 & 1 == 1;
        let shape = [VecShape::I8x16, VecShape::I16x8, VecShape::I32x4, VecShape::I64x2][(i >> 22 & 3) as usize];
        let low = |l: &mut Self, x: Value| {
            let z = l.b.vconst(0);
            l.b.insert_lane(VecShape::I64x2, z, 0, x)
        };
        let out = match o.vclass() {
            VClass::MOVI => {
                let rd = (o.aux >> 8 & 31) as usize;
                let q = o.aux >> 13 & 1 == 1;
                let hi = if q { o.imm } else { 0 };
                let k = o.imm as u128 | (hi as u128) << 64;
                let r = match o.aux >> 14 & 3 {
                    0 => self.b.vconst(k),
                    kind => {
                        let old = self.getv(rd);
                        let (op, k) = if kind == 2 {
                            (BinaryOp::Band, !(o.imm as u128 | (o.imm as u128) << 64) & if q { u128::MAX } else { u64::MAX as u128 })
                        } else {
                            (BinaryOp::Bor, k)
                        };
                        let k = self.b.vconst(k);
                        let r = self.b.vbinary(op, VecShape::I64x2, old, k);
                        if q { r } else { self.low_half(r) }
                    }
                };
                self.setv(rd, r);
                return;
            }
            VClass::FMOVI => {
                let r = self.b.vconst(o.imm as u128);
                self.setv((o.aux >> 8 & 31) as usize, r);
                return;
            }
            VClass::FMOVG => {
                let sf = i >> 31 == 1;
                let top = sf && i >> 22 & 3 == 2 && i >> 19 & 3 == 1;
                if i >> 16 & 7 == 6 {
                    let v = self.getv(rn);
                    let r = if sf {
                        self.b.extract_lane(VecShape::I64x2, v, top as u8)
                    } else {
                        let r = self.b.extract_lane(VecShape::I32x4, v, 0);
                        self.wide(r)
                    };
                    self.set(o.dst, r);
                    return;
                }
                let x = self.get(o.a);
                if top {
                    let old = self.getv(rd);
                    self.b.insert_lane(VecShape::I64x2, old, 1, x)
                } else {
                    let x = self.narrow(x, sf);
                    let x = self.wide(x);
                    low(self, x)
                }
            }
            VClass::F1 => {
                let v = self.getv(rn);
                let x = if i >> 22 & 3 == 1 {
                    self.b.extract_lane(VecShape::I64x2, v, 0)
                } else {
                    let x = self.b.extract_lane(VecShape::I32x4, v, 0);
                    self.wide(x)
                };
                low(self, x)
            }
            VClass::COPY => {
                let (imm5, imm4) = (i >> 16 & 31, i >> 11 & 15);
                let size = imm5.trailing_zeros().min(3);
                let index = (imm5 >> (size + 1)) as u8;
                let shape = [VecShape::I8x16, VecShape::I16x8, VecShape::I32x4, VecShape::I64x2][size as usize];
                let lane = shape.lane_ty();
                if u {
                    let v = self.getv(rn);
                    let x = self.b.extract_lane(shape, v, (imm4 >> size) as u8);
                    let old = self.getv(rd);
                    self.b.insert_lane(shape, old, index, x)
                } else if imm4 == 3 {
                    let x = self.get(o.a);
                    let x = self.b.int_cast(x, lane, false);
                    let old = self.getv(rd);
                    self.b.insert_lane(shape, old, index, x)
                } else if imm4 == 5 || imm4 == 7 {
                    let v = self.getv(rn);
                    let x = self.b.extract_lane(shape, v, index);
                    let x = if imm4 == 5 && !q { self.b.int_cast(x, Type::I32, true) } else { x };
                    let x = self.b.int_cast(x, Type::I64, imm4 == 5 && q);
                    self.set(o.dst, x);
                    return;
                } else {
                    let x = if imm4 == 0 {
                        let v = self.getv(rn);
                        self.b.extract_lane(shape, v, index)
                    } else {
                        let x = self.get(o.a);
                        self.b.int_cast(x, lane, false)
                    };
                    let r = self.b.splat(shape, x);
                    if q { r } else { self.low_half(r) }
                }
            }
            class => {
                let (a, b) = (self.getv(rn), self.getv(rm));
                let bits = VecShape::I64x2;
                let r = match class {
                    VClass::ADDSUB => self.b.vbinary(if u { BinaryOp::Isub } else { BinaryOp::Iadd }, shape, a, b),
                    VClass::CM3 => match (i >> 11 & 31, u) {
                        (0x11, true) => self.b.vicmp(IntCC::Eq, shape, a, b),
                        (0x11, false) => {
                            let t = self.b.vbinary(BinaryOp::Band, bits, a, b);
                            let z = self.b.vconst(0);
                            self.b.vicmp(IntCC::Ne, shape, t, z)
                        }
                        (6, u) => self.b.vicmp(if u { IntCC::Ugt } else { IntCC::Sgt }, shape, a, b),
                        (_, u) => self.b.vicmp(if u { IntCC::Uge } else { IntCC::Sge }, shape, a, b),
                    },
                    _ => {
                        let not = |l: &mut Self, v| l.b.vunary(UnaryOp::Bnot, bits, v);
                        match (u, i >> 22 & 3) {
                            (false, 0) => self.b.vbinary(BinaryOp::Band, bits, a, b),
                            (false, 1) => {
                                let b = not(self, b);
                                self.b.vbinary(BinaryOp::Band, bits, a, b)
                            }
                            (false, 2) => self.b.vbinary(BinaryOp::Bor, bits, a, b),
                            (false, _) => {
                                let b = not(self, b);
                                self.b.vbinary(BinaryOp::Bor, bits, a, b)
                            }
                            (true, 0) => self.b.vbinary(BinaryOp::Bxor, bits, a, b),
                            (true, k) => {
                                let d = self.getv(rd);
                                let (keep, other, mask) = match k {
                                    1 => (b, a, d),
                                    2 => (d, a, b),
                                    _ => {
                                        let m = not(self, b);
                                        (d, a, m)
                                    }
                                };
                                let t = self.b.vbinary(BinaryOp::Bxor, bits, keep, other);
                                let t = self.b.vbinary(BinaryOp::Band, bits, t, mask);
                                self.b.vbinary(BinaryOp::Bxor, bits, t, keep)
                            }
                        }
                    }
                };
                if q { r } else { self.low_half(r) }
            }
        };
        self.setv(rd, out);
    }

    fn low_half(&mut self, v: Value) -> Value {
        let m = self.b.vconst(u64::MAX as u128);
        self.b.vbinary(BinaryOp::Band, VecShape::I64x2, v, m)
    }

    fn mem(&mut self, p: usize, i: usize, o: &IrOp, miss: &(State, u32, ExitKind)) -> Result<(), String> {
        let ints = [Type::I8, Type::I16, Type::I32, Type::I64];
        let vector = matches!(o.op(), Op::LDV | Op::STV);
        let log = if vector { (o.aux >> 9 & 7) as usize } else { o.cc as usize };
        let write = matches!(o.op(), Op::ST | Op::STV);
        let (host, off) = self.address(p, i, o, 1 << log, write, miss)?;
        let rt = (o.aux & 31) as usize;
        match o.op() {
            Op::ST => {
                let v = self.get(o.b);
                let v = self.b.int_cast(v, ints[log], false);
                self.b.store(self.guest, v, host, off);
            }
            Op::STV => {
                let mut v = self.getv(rt);
                if log < 4 {
                    v = self.b.extract_lane(VecShape::I64x2, v, 0);
                    v = self.b.int_cast(v, ints[log], false);
                }
                self.b.store(self.guest, v, host, off);
            }
            Op::LDV => {
                let ty = if log == 4 { Type::V128 } else { ints[log] };
                let mut v = self.b.load(ty, self.guest, host, off);
                if log < 4 {
                    let x = self.wide(v);
                    let z = self.b.vconst(0);
                    v = self.b.insert_lane(VecShape::I64x2, z, 0, x);
                }
                self.setv(rt, v);
            }
            _ if o.dst == ZERO => {}
            _ => {
                let v = self.b.load(ints[log], self.guest, host, off);
                let (sign, is64) = (o.aux >> 7 & 1 == 1, o.aux >> 8 & 1 == 1);
                let v = if sign && !is64 { self.b.int_cast(v, Type::I32, true) } else { v };
                let v = self.b.int_cast(v, Type::I64, sign && is64);
                self.set(o.dst, v);
            }
        }
        Ok(())
    }

    fn alu(&mut self, o: &IrOp) {
        use BinaryOp::*;
        let w = o.w == 1;
        let op = o.op();
        let wrap = |l: &mut Self, v: Value| if w { v } else { l.wide(v) };
        let (a, b) = match op {
            Op::MOVI => {
                let v = self.i64(if w { o.imm as i64 } else { o.imm as u32 as i64 });
                return self.set(o.dst, v);
            }
            Op::CPULD => {
                let v = self.b.load(Type::I64, STATE, self.cpu, o.imm as i32);
                return self.set(o.dst, v);
            }
            Op::ADDI | Op::ADDIS | Op::SUBI | Op::SUBIS | Op::ANDI | Op::ANDIS | Op::ORRI | Op::EORI | Op::LSLI | Op::LSRI | Op::ASRI | Op::RORI | Op::CCMPI | Op::CCMNI => {
                let a = self.get(o.a);
                (a, self.i64(o.imm as i64))
            }
            Op::ADD | Op::ADDS | Op::SUB | Op::SUBS | Op::AND | Op::ANDS | Op::BIC | Op::BICS | Op::ORR | Op::ORN | Op::EOR | Op::EON
            | Op::LSLV | Op::LSRV | Op::ASRV | Op::RORV | Op::EXTR | Op::MADD | Op::MSUB | Op::SMADDL | Op::SMSUBL | Op::UMADDL
            | Op::UMSUBL | Op::SMULH | Op::UMULH | Op::UDIV | Op::SDIV | Op::CSEL | Op::CSINC | Op::CSINV | Op::CSNEG | Op::CCMPR | Op::CCMNR => {
                let a = self.get(o.a);
                (a, self.get(o.b))
            }
            _ => {
                let a = self.get(o.a);
                (a, a)
            }
        };
        let (na, nb) = match b {
            b if self.b.func.iconst_value(b).is_some() => {
                let k = self.b.func.iconst_value(b).unwrap() as u64;
                (self.narrow(a, w), self.imm(k, w))
            }
            b => (self.narrow(a, w), self.narrow(b, w)),
        };
        let r = match op {
            Op::ADD | Op::ADDS | Op::ADDI | Op::ADDIS => self.bin(Iadd, na, nb),
            Op::SUBI | Op::SUBIS if w => self.b.iadd_imm(a, (o.imm as i64).wrapping_neg()),
            Op::SUB | Op::SUBS | Op::SUBI | Op::SUBIS => self.bin(Isub, na, nb),
            Op::AND | Op::ANDS | Op::ANDI | Op::ANDIS => self.bin(Band, na, nb),
            Op::BIC | Op::BICS | Op::ORN | Op::EON => {
                let n = self.b.unary(UnaryOp::Bnot, self.b.ty(nb), nb);
                self.bin(if op == Op::ORN { Bor } else if op == Op::EON { Bxor } else { Band }, na, n)
            }
            Op::ORR | Op::ORRI => self.bin(Bor, na, nb),
            Op::EOR | Op::EORI => self.bin(Bxor, na, nb),
            Op::LSLI | Op::LSLV => self.bin(Ishl, na, nb),
            Op::LSRI | Op::LSRV => self.bin(Ushr, na, nb),
            Op::ASRI | Op::ASRV => self.bin(Sshr, na, nb),
            Op::RORI | Op::RORV => self.bin(Rotr, na, nb),
            Op::MOV => na,
            Op::MOVK => {
                let keep = self.imm(!(0xffff << o.cc), w);
                let x = self.bin(Band, na, keep);
                let k = self.imm(o.imm, w);
                self.bin(Bor, x, k)
            }
            Op::EXTR if o.imm == 0 => nb,
            Op::EXTR if o.a == o.b => {
                let k = self.imm(o.imm, w);
                self.bin(Rotr, na, k)
            }
            Op::EXTR => {
                let k = self.imm(o.imm, w);
                let lo = self.bin(Ushr, nb, k);
                let k = self.imm(if w { 64 } else { 32 } - o.imm, w);
                let hi = self.bin(Ishl, na, k);
                self.bin(Bor, lo, hi)
            }
            Op::MADD | Op::MSUB | Op::SMADDL | Op::SMSUBL | Op::UMADDL | Op::UMSUBL => {
                let (na, nb) = if matches!(op, Op::MADD | Op::MSUB) {
                    (na, nb)
                } else {
                    let signed = matches!(op, Op::SMADDL | Op::SMSUBL);
                    let (x, y) = (self.narrow(a, false), self.narrow(b, false));
                    (self.b.int_cast(x, Type::I64, signed), self.b.int_cast(y, Type::I64, signed))
                };
                let m = self.bin(Imul, na, nb);
                let c = self.get(o.cc);
                let c = if self.b.ty(m) == Type::I32 { self.narrow(c, false) } else { c };
                self.bin(if matches!(op, Op::MADD | Op::SMADDL | Op::UMADDL) { Iadd } else { Isub }, c, m)
            }
            Op::SMULH => self.bin(Smulhi, a, b),
            Op::UMULH => self.bin(Umulhi, a, b),
            Op::UDIV => {
                let zero = self.b.icmp_imm(IntCC::Eq, nb, 0);
                let one = self.imm(1, w);
                let d = self.b.select(zero, one, nb);
                let q = self.bin(Udiv, na, d);
                let z = self.imm(0, w);
                self.b.select(zero, z, q)
            }
            Op::SDIV => {
                let zero = self.b.icmp_imm(IntCC::Eq, nb, 0);
                let minus = self.b.icmp_imm(IntCC::Eq, nb, -1);
                let special = self.b.bor(zero, minus);
                let one = self.imm(1, w);
                let d = self.b.select(special, one, nb);
                let q = self.bin(Sdiv, na, d);
                let z = self.imm(0, w);
                let neg = self.bin(Isub, z, na);
                let q = self.b.select(minus, neg, q);
                self.b.select(zero, z, q)
            }
            Op::CLZ => self.b.unary(UnaryOp::Clz, self.b.ty(na), na),
            Op::RBIT => self.b.unary(UnaryOp::Bitrev, self.b.ty(na), na),
            Op::REV64 => self.b.unary(UnaryOp::Bswap, Type::I64, a),
            Op::REV32 => {
                let x = self.narrow(a, false);
                let x = self.b.unary(UnaryOp::Bswap, Type::I32, x);
                self.wide(x)
            }
            Op::CSEL | Op::CSINC | Op::CSINV | Op::CSNEG => {
                let c = self.cond(o.cc);
                let e = match op {
                    Op::CSINC => {
                        let one = self.imm(1, w);
                        self.b.iadd(nb, one)
                    }
                    Op::CSINV => self.b.unary(UnaryOp::Bnot, self.b.ty(nb), nb),
                    Op::CSNEG => self.b.unary(UnaryOp::Ineg, self.b.ty(nb), nb),
                    _ => nb,
                };
                self.b.select(c, na, e)
            }
            Op::CCMPR | Op::CCMNR | Op::CCMPI | Op::CCMNI => {
                let kind = if matches!(op, Op::CCMPR | Op::CCMPI) { FlagKind::Sub } else { FlagKind::Add };
                let c = self.cond(o.cc);
                self.s.flags = Flags::Cond { c, kind, w64: w, a, b, imm: o.aux };
                return;
            }
            other => unreachable!("{other:?} is not supported"),
        };
        let r = if self.b.ty(r) == Type::I32 { wrap(self, r) } else { r };
        if let Some(kind) = flag_kind(op) {
            let (a, b) = if kind == FlagKind::Logic { (r, r) } else { (a, b) };
            self.s.flags = Flags::Lazy { kind, w64: w, a, b, gate: None };
        }
        self.set(o.dst, r);
    }

    // ------------------------------------------------------------ region

    fn scan(&self) -> Used {
        let mut u = Used { read: 0, written: 0, vread: 0, vwritten: 0, flags_first: false, flags_last: None };
        for p in &self.r.parts {
            for o in &p.ir.ops {
                let (r, w, vr, vw) = uses(o);
                u.read |= r;
                u.written |= w;
                u.vread |= vr;
                u.vwritten |= vw;
                u.flags_first |= reads_flags(o.op()) && u.flags_last.is_none();
                if writes_flags(o.op()) {
                    u.flags_last = Some((o.op(), o.w == 1));
                }
            }
        }
        u
    }

    fn run(&mut self) -> Result<(), String> {
        self.dtlb = Some(self.b.load(Type::I64, STATE, self.env, self.at.dtlb));
        let looped = self.r.loops();
        let mut head = None;
        let mut carried: Vec<Result<usize, usize>> = Vec::new();
        if looped {
            let u = self.scan();
            let mut args = Vec::new();
            for r in 0..32 {
                if (u.read | u.written) >> r & 1 == 1 {
                    let v = self.load_x(r);
                    self.s.x[r] = Some(v);
                    if u.written >> r & 1 == 1 {
                        carried.push(Ok(r));
                        args.push(v);
                    }
                }
                if (u.vread | u.vwritten) >> r & 1 == 1 {
                    let v = self.getv(r);
                    if u.vwritten >> r & 1 == 1 {
                        carried.push(Err(r));
                        args.push(v);
                    }
                }
            }
            let h = self.b.create_block();
            self.s.dirty = u.written as u32;
            self.s.vdirty = u.vwritten;
            for c in &carried {
                match *c {
                    Ok(r) => self.s.x[r] = Some(self.b.append_block_param(h, Type::I64)),
                    Err(r) => self.s.v[r] = Some(self.b.append_block_param(h, Type::V128)),
                }
            }
            if let Some((op, w64)) = u.flags_last {
                match flag_kind(op) {
                    Some(kind) if !u.flags_first => {
                        let zero = self.i64(0);
                        args.push(zero);
                        let a = self.b.append_block_param(h, Type::I64);
                        let mut b = a;
                        if kind != FlagKind::Logic {
                            args.push(zero);
                            b = self.b.append_block_param(h, Type::I64);
                        }
                        args.push(zero);
                        let gate = Some(self.b.append_block_param(h, Type::I64));
                        self.s.flags = Flags::Lazy { kind, w64, a, b, gate };
                    }
                    _ => {
                        let v = self.pack(Flags::Mem);
                        args.push(v);
                        let v = self.b.append_block_param(h, Type::I32);
                        self.s.flags = Flags::Packed { v, dirty: true };
                    }
                }
            }
            self.b.jump(h, &args);
            self.b.switch_to_block(h);
            head = Some((h, self.s.flags));
        }
        for p in 0..self.r.parts.len() {
            if self.part(p)? {
                return Ok(());
            }
        }
        let (h, flags_in) = head.expect("only a loop falls out of its last part");
        let icount = self.at.icount;
        let n = self.b.load(Type::I64, MemFlags::trusted(), self.cpu, icount);
        let n = self.b.iadd_imm(n, self.icount as i64);
        self.b.store(MemFlags::trusted(), n, self.cpu, icount);
        let mut args: Vec<Value> = carried.iter().map(|c| match *c {
            Ok(r) => self.s.x[r].unwrap(),
            Err(r) => self.s.v[r].unwrap(),
        }).collect();
        match flags_in {
            Flags::Lazy { kind, .. } => {
                let Flags::Lazy { a, b, gate: None, .. } = self.s.flags else { return Err("flags at the back edge".into()) };
                args.push(a);
                if kind != FlagKind::Logic {
                    args.push(b);
                }
                let one = self.i64(1);
                args.push(one);
            }
            Flags::Packed { .. } => {
                let v = self.pack(self.s.flags);
                args.push(v);
            }
            _ => {}
        }
        let stop = self.b.load(Type::I32, MemFlags::trusted().with(MemFlags::VOLATILE), self.env, self.at.interrupt);
        let stop = self.b.icmp_imm(IntCC::Ne, stop, 0);
        let out = self.b.create_block();
        self.b.set_cold(out);
        self.b.brif(stop, out, &[], h, &args);
        self.b.switch_to_block(out);
        let s = self.s.clone();
        self.leave(&s, ExitKind::Chain { pc: self.r.pc }, None, 0)
    }

    /// Lowers one part; true when it ended the function.
    fn part(&mut self, p: usize) -> Result<bool, String> {
        let r = self.r;
        let part = &r.parts[p];
        let start = self.icount;
        let end = start + part.ir.words.len() as u32;
        let on = match part.next {
            Next::Exit => None,
            Next::Part(pc) => Some(pc),
            Next::Loop => Some(r.pc),
        };
        let mut miss = (self.s.clone(), start, ExitKind::Indirect);
        let mut insn = usize::MAX;
        for (i, o) in part.ir.ops.iter().enumerate() {
            let k = part.ir.insn_of[i] as usize;
            let pc = part.ir.pc + 4 * k as u64;
            if part.stop == Some(k) {
                let s = self.s.clone();
                self.leave(&s, ExitKind::Chain { pc }, None, start + k as u32)?;
                return Ok(true);
            }
            if k != insn {
                insn = k;
                miss = (self.s.clone(), start + k as u32, ExitKind::Interpret { pc, insn: part.ir.words[k] });
            }
            match o.op() {
                Op::NOP => {}
                Op::FENCE => self.b.fence(AtomicOrdering::SeqCst),
                Op::LD | Op::ST | Op::LDV | Op::STV => self.mem(p, i, o, &miss)?,
                Op::VOP => self.vop(o),
                Op::SPCHK => {
                    let v = self.get(o.a);
                    let (base, off) = dec(&self.b, v);
                    if !self.sp_checked.iter().any(|&(b, k)| b == base && (off - k) % 16 == 0) {
                        let x = self.b.band_imm(v, 15);
                        let ok = self.b.icmp_imm(IntCC::Eq, x, 0);
                        self.side_exit(ok, false, &miss.0, miss.2, miss.1, true)?;
                        self.sp_checked.push((base, off));
                    }
                }
                Op::JMP => {
                    if on == Some(o.imm) {
                        self.icount = end;
                        return Ok(false);
                    }
                    let s = self.s.clone();
                    self.leave(&s, ExitKind::Chain { pc: o.imm }, None, end)?;
                    return Ok(true);
                }
                Op::JMPIND => {
                    let t = self.get(o.a);
                    if let Some(pc) = on {
                        if self.b.func.iconst_value(t) != Some(pc as i64) {
                            let want = self.i64(pc as i64);
                            let same = self.b.icmp(IntCC::Eq, t, want);
                            let out = self.b.create_block();
                            let next = self.b.create_block();
                            self.b.set_cold(out);
                            self.b.brif(same, next, &[], out, &[]);
                            self.b.switch_to_block(out);
                            let s = self.s.clone();
                            self.leave(&s, ExitKind::Indirect, Some(t), end)?;
                            self.b.switch_to_block(next);
                        }
                        self.icount = end;
                        return Ok(false);
                    }
                    let s = self.s.clone();
                    self.leave(&s, ExitKind::Indirect, Some(t), end)?;
                    return Ok(true);
                }
                Op::BCOND | Op::CBZ | Op::CBNZ | Op::TBZ | Op::TBNZ => {
                    let fall = part.ir.ops[i + 1].imm;
                    let c = match o.op() {
                        Op::BCOND => self.cond(o.cc),
                        Op::CBZ | Op::CBNZ => {
                            let v = self.get(o.a);
                            let v = self.narrow(v, o.w == 1);
                            self.b.icmp_imm(if o.op() == Op::CBZ { IntCC::Eq } else { IntCC::Ne }, v, 0)
                        }
                        _ => {
                            let v = self.get(o.a);
                            let v = self.b.band_imm(v, (1u64 << o.cc) as i64);
                            self.b.icmp_imm(if o.op() == Op::TBZ { IntCC::Eq } else { IntCC::Ne }, v, 0)
                        }
                    };
                    let s = self.s.clone();
                    self.icount = end;
                    if on == Some(o.imm) {
                        self.side_exit(c, false, &s, ExitKind::Chain { pc: fall }, end, 1.0 - part.taken0 < COLD)?;
                        return Ok(false);
                    }
                    self.side_exit(c, true, &s, ExitKind::Chain { pc: o.imm }, end, on.is_some() && part.taken0 < COLD)?;
                    if on == Some(fall) {
                        return Ok(false);
                    }
                    self.leave(&s, ExitKind::Chain { pc: fall }, None, end)?;
                    return Ok(true);
                }
                _ => self.alu(o),
            }
        }
        Err("block without a terminator".into())
    }
}
