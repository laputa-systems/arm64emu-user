//! What the profiled blocks execute, by IR operation.

use crate::emu::{Emu, Op};
use crate::profile::BlockProfile;
use std::collections::HashMap;

/// Decodes a profiled block after putting its words where the guest had them.
pub fn decode(emu: &mut Emu, b: &BlockProfile) -> crate::emu::IrBlock {
    emu.put_code(b.key.pc, &b.key.words);
    emu.block(b.key.pc, &b.key.words)
}

pub fn report(emu: &mut Emu, blocks: &[BlockProfile]) {
    let mut by_op: HashMap<String, u64> = HashMap::new();
    let (mut insns, mut ops) = (0, 0);
    for b in blocks {
        let ir = decode(emu, b);
        insns += b.entries * b.key.words.len() as u64;
        for o in &ir.ops {
            ops += b.entries;
            let name = match o.op() {
                Op::VOP => format!("VOP.{:?}", o.vclass()),
                Op::ATOMIC => format!("ATOMIC.{}", o.aux & 0xff),
                Op::CALL1 => format!("CALL1.{:08x}", o.aux & 0xffe0_0000),
                op => format!("{op:?}"),
            };
            *by_op.entry(name).or_default() += b.entries;
        }
    }
    println!("guest insns {insns}, ir ops {ops}");
    let mut v: Vec<_> = by_op.into_iter().collect();
    v.sort_by_key(|(name, n)| (std::cmp::Reverse(*n), name.clone()));
    for (name, n) in v.iter().take(90) {
        println!("{name:<18} {:>8.4}% of insns", 100.0 * *n as f64 / insns as f64);
    }
}
