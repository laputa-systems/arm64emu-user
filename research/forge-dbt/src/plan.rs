//! What a tier that compiles in each process, after a block has run `threshold`
//! times there, would compile and what share of the instructions it would run.

use crate::emu::Emu;
use crate::profile::{BlockKey, Cache};
use crate::region::{MAX_BLOCKS, Program};
use std::collections::{HashMap, HashSet};

struct Trace {
    /// Blocks with the chance that an entry of the region reaches them.
    parts: Vec<(usize, f64)>,
    insns: usize,
}

pub fn report(emu: &mut Emu, p: &Program, caches: &[Cache]) {
    let index: HashMap<&BlockKey, usize> = p.blocks.iter().enumerate().map(|(i, b)| (&b.key, i)).collect();
    let mut traces: HashMap<usize, Option<Trace>> = HashMap::new();
    let total: u64 = caches.iter().map(|c| c.guest_insns).sum();
    println!("threshold  regions  region insns  distinct regions  distinct insns  share of instructions in tier two");
    for shift in (10..=20).rev() {
        let threshold = 1u64 << shift;
        let (mut regions, mut insns, mut covered) = (0u64, 0u64, 0f64);
        let mut distinct: HashSet<usize> = HashSet::new();
        for c in caches {
            // Entries of each block that no earlier region takes in.
            let mut left: HashMap<usize, f64> = c.hot.iter().map(|b| (index[&b.key], b.entries as f64)).collect();
            let mut heads: Vec<(u64, usize)> = c.hot.iter().filter(|b| b.entries >= threshold).map(|b| (b.entries * b.key.words.len() as u64, index[&b.key])).collect();
            heads.sort_by_key(|&(w, i)| (std::cmp::Reverse(w), i));
            for (_, head) in heads {
                let entries = left[&head];
                if entries < threshold as f64 {
                    continue;
                }
                let trace = traces.entry(head).or_insert_with(|| {
                    let r = p.region(emu, head, MAX_BLOCKS)?;
                    let mut reach = 1.0;
                    let mut parts = Vec::new();
                    for part in &r.parts {
                        parts.push((part.index, reach));
                        reach *= part.taken0.max(1.0 - part.taken0);
                    }
                    Some(Trace { parts, insns: r.insns() })
                });
                let Some(t) = trace else { continue };
                regions += 1;
                insns += t.insns as u64;
                distinct.insert(head);
                let runs = entries - threshold as f64;
                for &(b, reach) in &t.parts {
                    if let Some(l) = left.get_mut(&b) {
                        let taken = (runs * reach).min(*l);
                        *l -= taken;
                        covered += taken * p.blocks[b].key.words.len() as f64;
                    }
                }
            }
        }
        let shared: usize = distinct.iter().filter_map(|h| traces[h].as_ref()).map(|t| t.insns).sum();
        println!("{threshold:>9} {regions:>8} {insns:>13} {:>17} {shared:>15} {:>8.1}%", distinct.len(), 100.0 * covered / total as f64);
    }
}
