//! Picks what a second tier would compile: a hot block and the blocks that
//! usually follow it, as one single-entry trace.

use crate::emu::{Emu, IrBlock, Op};
use crate::lower::supported;
use crate::profile::{BlockProfile, Cache, merge};
use std::collections::HashMap;

pub const MAX_BLOCKS: usize = 16;
pub const MAX_INSNS: usize = 128;
/// A successor joins the trace when it takes at least this share of the exits.
const FOLLOW: f64 = 0.6;
const RET: u32 = 0xd65f_03c0;

/// How control leaves a part of the trace on its usual path.
#[derive(Copy, Clone, Debug, PartialEq, Eq)]
pub enum Next {
    /// Out of the region.
    Exit,
    /// To the next part, whose guest address is given.
    Part(u64),
    /// Back to the first part.
    Loop,
}

pub struct Part {
    /// The block in `Program::blocks`.
    pub index: usize,
    pub ir: IrBlock,
    pub next: Next,
    /// The guest instruction the region stops before: tier one takes over there.
    pub stop: Option<usize>,
    /// Share of the exits that take slot 0, for block placement.
    pub taken0: f64,
}

pub struct Region {
    pub pc: u64,
    pub parts: Vec<Part>,
}

impl Region {
    pub fn insns(&self) -> usize {
        self.parts.iter().map(|p| p.stop.unwrap_or(p.ir.words.len())).sum()
    }
    pub fn loops(&self) -> bool {
        self.parts.last().unwrap().next == Next::Loop
    }
}

pub struct Program {
    /// Hottest first.
    pub blocks: Vec<BlockProfile>,
    /// Some of the caches each block was seen in: the profile mixes programs
    /// that load different code at the same address.
    seen: Vec<Vec<u32>>,
    by_pc: HashMap<u64, Vec<u32>>,
}

const SEEN: usize = 64;

impl Program {
    pub fn new(caches: &[Cache]) -> Self {
        let blocks = merge(caches);
        let index: HashMap<_, _> = blocks.iter().enumerate().map(|(i, b)| (&b.key, i as u32)).collect();
        let mut seen = vec![Vec::new(); blocks.len()];
        for (c, cache) in caches.iter().enumerate() {
            for b in &cache.hot {
                let s = &mut seen[index[&b.key] as usize];
                if s.len() < SEEN {
                    s.push(c as u32);
                }
            }
        }
        let mut by_pc: HashMap<u64, Vec<u32>> = HashMap::new();
        for (i, b) in blocks.iter().enumerate() {
            by_pc.entry(b.key.pc).or_default().push(i as u32);
        }
        Program { blocks, seen, by_pc }
    }

    fn successor(&self, from: usize, pc: u64) -> Option<usize> {
        let at = self.by_pc.get(&pc)?;
        at.iter()
            .copied()
            .find(|&b| self.seen[b as usize].iter().any(|c| self.seen[from].contains(c)))
            .map(|b| b as usize)
    }

    /// The trace headed by block `head`, or `None` when its first
    /// instruction is outside the subset. `max_blocks` 1 gives the block alone.
    pub fn region(&self, emu: &mut Emu, head: usize, max_blocks: usize) -> Option<Region> {
        let mut parts: Vec<Part> = Vec::new();
        let mut calls: Vec<u64> = Vec::new();
        let (mut at, mut insns) = (head, 0);
        loop {
            let b = &self.blocks[at];
            emu.put_code(b.key.pc, &b.key.words);
            let ir = emu.block(b.key.pc, &b.key.words);
            let stop = ir.ops.iter().position(|o| !supported(o)).map(|i| ir.insn_of[i] as usize);
            if parts.is_empty() && stop == Some(0) {
                return None;
            }
            let exits = (b.taken[0] + b.taken[1]).max(1);
            let taken0 = b.taken[0] as f64 / exits as f64;
            insns += b.key.words.len();
            let last = ir.ops.last().unwrap().op();
            let next_pc = if stop.is_some() {
                None
            } else if last == Op::JMPIND {
                (*b.key.words.last().unwrap() == RET).then(|| calls.pop()).flatten()
            } else if taken0 >= FOLLOW {
                Some(b.exit_pc[0])
            } else if 1.0 - taken0 >= FOLLOW {
                Some(b.exit_pc[1])
            } else {
                None
            };
            if stop.is_none() && last == Op::JMP && b.key.words.last().unwrap() >> 26 == 0x25 {
                calls.push(b.key.pc + 4 * b.key.words.len() as u64);
            }
            parts.push(Part { index: at, ir, next: Next::Exit, stop, taken0 });
            let Some(pc) = next_pc else { break };
            if pc == self.blocks[head].key.pc {
                parts.last_mut().unwrap().next = Next::Loop;
                break;
            }
            if parts.len() == max_blocks || parts.iter().any(|p| p.ir.pc == pc) {
                break;
            }
            let Some(n) = self.successor(at, pc) else { break };
            if insns + self.blocks[n].key.words.len() > MAX_INSNS {
                break;
            }
            let ops = &self.blocks[n].key;
            emu.put_code(ops.pc, &ops.words);
            if emu.block(ops.pc, &ops.words).ops.first().is_none_or(|o| !supported(o)) {
                break;
            }
            parts.last_mut().unwrap().next = Next::Part(pc);
            at = n;
        }
        Some(Region { pc: self.blocks[head].key.pc, parts })
    }
}
