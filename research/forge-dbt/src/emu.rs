//! The emulator's frontend, emitter and interpreter, linked in through shim.c.
//! All of it is per-thread state in C, so an [`Emu`] stays on one thread.

use std::ffi::c_void;
use std::marker::PhantomData;
use std::sync::atomic::AtomicU32;

macro_rules! numbered {
    ($(#[$doc:meta])* $name:ident: $($v:ident)*) => {
        $(#[$doc])*
        #[allow(clippy::upper_case_acronyms, non_camel_case_types, dead_code)]
        #[repr(u8)]
        #[derive(Copy, Clone, Debug, PartialEq, Eq, Hash, PartialOrd, Ord)]
        pub enum $name { $($v),* }
        impl $name {
            pub const ALL: &[Self] = &[$(Self::$v),*];
        }
    };
}

numbered! {
    /// `IRO_*` of src/jit/ir.h, in its order.
    Op: NOP MOVI MOV MOVK ADD ADDS SUB SUBS ADC ADCS SBC SBCS AND ANDS BIC BICS ORR ORN EOR EON ADDI ADDIS SUBI SUBIS ANDI ANDIS ORRI EORI LSLI LSRI ASRI RORI LSLV LSRV ASRV RORV EXTR MADD MSUB SMADDL SMSUBL UMADDL UMSUBL SMULH UMULH UDIV SDIV CLZ REV64 REV32 RBIT CSEL CSINC CSINV CSNEG CCMPR CCMNR CCMPI CCMNI LD ST LDV STV SPCHK JMP BCOND CBZ CBNZ TBZ TBNZ JMPIND CALL1 CPULD CPUST FENCE VOP ATOMIC
}
numbered! {
    /// `VC_*` of src/jit/ir.h, in its order (`MISC2` is `VC_2MISC`).
    VClass: BITW ADDSUB CM3 SHIFTI MINMAX MUL3 PAIRI MISC2 ACROSS VF3S VFCM MOVI COPY F2 F1 F3 FCMP FCCMP FCSEL FMOVI FMOVG CVTIF CVTFI FCVT S3S SSHIFTI FCVTH H1 H2 H3 VH3 VHCM VH2M VHMULX VHEST VMISCF FRINTS FX3 FS3 FPAIRS FELEM FSELEM FSMISC VH3X
}

/// `IROp` of src/jit/ir.h.
#[repr(C)]
#[derive(Copy, Clone, Debug, Default)]
pub struct IrOp {
    pub imm: u64,
    pub imm2pc: u64,
    pub aux: u32,
    pub op: u8,
    pub w: u8,
    pub dst: u8,
    pub a: u8,
    pub b: u8,
    pub cc: u8,
    pub flags_dead: u8,
    pub icnt: u8,
}

impl IrOp {
    pub fn op(&self) -> Op {
        Op::ALL[self.op as usize]
    }
    pub fn vclass(&self) -> VClass {
        VClass::ALL[(self.aux & 0x3f) as usize]
    }
}

/// One guest basic block as the emulator's linear IR.
#[derive(Clone, Debug)]
pub struct IrBlock {
    pub pc: u64,
    pub words: Vec<u32>,
    pub ops: Vec<IrOp>,
    /// Guest instruction (index into `words`) each op belongs to.
    pub insn_of: Vec<u8>,
}

/// Offsets into `CPU` and `JitEnv`, in the order of `fd_layout`.
#[repr(C)]
#[derive(Copy, Clone, Debug, Default)]
pub struct Layout {
    pub cpu_size: u32,
    pub x: i32,
    pub pc: i32,
    pub nzcv: i32,
    pub sp: i32,
    pub v: i32,
    pub fpcr: i32,
    pub fpsr: i32,
    pub tpidr: i32,
    pub icount: i32,
    pub excl_valid: i32,
    pub excl_addr: i32,
    pub excl_size: i32,
    pub excl_val: i32,
    pub interrupt: i32,
    pub dtlb: i32,
    pub helper_exec1: i32,
    pub helper_exec1_ic: i32,
    pub jcache: i32,
    pub jcache_slots: u32,
    irop_size: u32,
    op_count: u32,
}

#[repr(transparent)]
#[derive(Copy, Clone)]
pub struct JBlock(*mut c_void);

// The `safe` ones have no precondition beyond fd_init, which Emu::new calls,
// and one thread, which Emu's marker keeps.
unsafe extern "C" {
    safe fn fd_init();
    safe fn fd_cpu() -> *mut u8;
    safe fn fd_env() -> *mut u8;
    fn fd_layout(o: *mut Layout);
    safe fn fd_map(va: u64, len: u64, prot: u32) -> i32;
    fn fd_put(va: u64, src: *const u8, len: usize) -> i64;
    safe fn fd_host(va: u64) -> *mut u8;
    fn fd_frontend(pc: u64, max_insns: u32, ops: *mut IrOp, n: *mut u32, ninsns: *mut u32) -> u32;
    safe fn fd_interpret(n: u64) -> u64;
    safe fn fd_take_fault() -> i32;
    fn fd_install(pc: u64, code: *const u8, len: u32, entry: u32, epi: *const u32, nepi: u32, chain: *const [u64; 2], nchain: u32) -> *const u8;
    safe fn fd_flush();
    safe fn fd_translate(pc: u64) -> JBlock;
    safe fn fd_code_len() -> u32;
    fn fd_code(b: JBlock) -> *const u8;
    fn fd_enter(code: *const u8) -> u32;
}

pub const PAGE: u64 = 4096;
pub const READ: u32 = 1;
pub const WRITE: u32 = 2;
pub const EXEC: u32 = 4;
const MAX_OPS: usize = 128 * 4 + 8;

pub struct Emu {
    pub at: Layout,
    mapped: std::collections::HashSet<u64>,
    not_send: PhantomData<*mut ()>,
}

impl Emu {
    pub fn new() -> Self {
        let mut at = Layout::default();
        fd_init();
        // SAFETY: Layout has the fields fd_layout writes; the asserts below
        // check its last two.
        unsafe { fd_layout(&mut at) };
        assert_eq!(at.irop_size as usize, size_of::<IrOp>());
        assert_eq!(at.op_count as usize, Op::ALL.len());
        Emu { at, mapped: Default::default(), not_send: PhantomData }
    }

    pub fn map(&mut self, page: u64, prot: u32) {
        assert_eq!(page % PAGE, 0);
        if self.mapped.insert(page) {
            assert_eq!(fd_map(page, PAGE, prot), 0, "mapping {page:#x}");
        }
    }

    /// Maps fresh pages that are contiguous on the host too.
    pub fn map_run(&mut self, va: u64, pages: u64, prot: u32) {
        assert_eq!(fd_map(va, pages * PAGE, prot), 0, "mapping {va:#x}");
    }

    /// Host address of a mapped, readable guest page.
    pub fn host(&self, va: u64) -> *mut u8 {
        let p = fd_host(va);
        assert!(!p.is_null(), "{va:#x} is not mapped");
        p
    }

    pub fn put_code(&mut self, pc: u64, words: &[u32]) {
        let bytes: Vec<u8> = words.iter().flat_map(|w| w.to_le_bytes()).collect();
        for page in (pc & !(PAGE - 1)..pc + bytes.len() as u64).step_by(PAGE as usize) {
            self.map(page, READ | EXEC);
        }
        // SAFETY: `bytes` is readable for its length.
        assert_eq!(unsafe { fd_put(pc, bytes.as_ptr(), bytes.len()) }, 0);
    }

    fn frontend(&self, pc: u64, max: u32) -> (u32, Vec<IrOp>) {
        let mut ops = vec![IrOp::default(); MAX_OPS];
        let (mut n, mut native) = (0, 0);
        // SAFETY: `ops` holds the largest block the frontend makes.
        let guest = unsafe { fd_frontend(pc, max, ops.as_mut_ptr(), &mut n, &mut native) };
        ops.truncate(n as usize);
        (guest, ops)
    }

    /// Decodes the block at `pc`, whose words must already be in guest memory.
    pub fn block(&self, pc: u64, words: &[u32]) -> IrBlock {
        let count = words.len() as u32;
        let (guest, ops) = self.frontend(pc, count);
        assert_eq!(guest, count, "block at {pc:#x} decodes to another length");
        let mut insn_of = Vec::with_capacity(ops.len());
        for k in 1..count {
            let (_, prefix) = self.frontend(pc, k);
            insn_of.resize(prefix.len() - 1, (k - 1) as u8);
        }
        insn_of.resize(ops.len(), (count - 1) as u8);
        IrBlock { pc, words: words.to_vec(), ops, insn_of }
    }

    pub fn cpu(&self) -> *mut u8 {
        fd_cpu()
    }
    pub fn env(&self) -> *mut u8 {
        fd_env()
    }
    fn cpu_u64(&self, offset: i32) -> *mut u64 {
        // SAFETY: `offset` comes from fd_layout, inside the CPU.
        unsafe { self.cpu().add(offset as usize) as *mut u64 }
    }
    pub fn pc(&self) -> u64 {
        // SAFETY: an aligned field of the live CPU.
        unsafe { self.cpu_u64(self.at.pc).read() }
    }
    pub fn set_pc(&self, pc: u64) {
        // SAFETY: an aligned field of the live CPU.
        unsafe { self.cpu_u64(self.at.pc).write(pc) }
    }
    /// Guest instructions retired so far.
    pub fn icount(&self) -> u64 {
        // SAFETY: an aligned field of the live CPU.
        unsafe { self.cpu_u64(self.at.icount).read() }
    }
    /// The flag that generated code polls.
    pub fn interrupt(&self) -> &'static AtomicU32 {
        // SAFETY: the JitEnv is a thread-local of the thread that made the
        // Emu, which is the main thread; the field is only used atomically.
        unsafe { &*(self.env().add(self.at.interrupt as usize) as *const AtomicU32) }
    }

    pub fn interpret(&self, n: u64) -> u64 {
        fd_interpret(n)
    }
    pub fn take_fault(&self) -> bool {
        fd_take_fault() != 0
    }

    /// Puts a compiled region in the translation cache; its entry point.
    pub fn install(&self, pc: u64, code: &[u8], entry: u32, epi: &[u32], chain: &[[u64; 2]]) -> *const u8 {
        // SAFETY: every pointer goes with its length; the sites lie in `code`
        // because image.rs recorded them while writing it.
        let p = unsafe { fd_install(pc, code.as_ptr(), code.len() as u32, entry, epi.as_ptr(), epi.len() as u32, chain.as_ptr(), chain.len() as u32) };
        assert!(!p.is_null(), "translation cache is full");
        p
    }

    /// Drops every translation of the existing emitter.
    pub fn flush(&self) {
        fd_flush()
    }
    /// Translates with the existing emitter: the block and its host bytes.
    pub fn translate(&self, pc: u64) -> (JBlock, u32) {
        let b = fd_translate(pc);
        assert!(!b.0.is_null(), "no translation at {pc:#x}");
        (b, fd_code_len())
    }
    pub fn code(&self, b: JBlock) -> *const u8 {
        // SAFETY: `b` came from fd_translate and no flush drops the arena.
        unsafe { fd_code(b) }
    }

    /// Runs native code that follows the emitter's block convention.
    ///
    /// # Safety
    /// `code` must be a translation from [`Emu::translate`] still in the cache,
    /// or an installed region that keeps the same convention.
    pub unsafe fn enter(&self, code: *const u8) -> u32 {
        // SAFETY: as this function requires.
        unsafe { fd_enter(code) }
    }
}
