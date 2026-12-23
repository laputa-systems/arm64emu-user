//! Reads the per-process block profiles that an emulator built with
//! `-DA64_TIERPROF` writes (`tier_dump` in src/jit/jit.c).

use std::collections::HashMap;
use std::path::Path;

const MAGIC: u64 = 0x31_5245_4954_3436;
pub const BUCKETS: usize = 40;

#[derive(Clone, Debug, PartialEq, Eq, Hash, PartialOrd, Ord)]
pub struct BlockKey {
    pub pc: u64,
    pub words: Vec<u32>,
}

#[derive(Clone, Debug)]
pub struct BlockProfile {
    pub key: BlockKey,
    pub entries: u64,
    pub taken: [u64; 2],
    pub exit_pc: [u64; 2],
}

/// One translation cache: what one guest thread ran between two flushes.
pub struct Cache {
    pub translated: u64,
    pub guest_insns: u64,
    /// Per log2(entries): blocks, entries, guest instructions.
    pub hist: [[u64; 3]; BUCKETS],
    pub hot: Vec<BlockProfile>,
}

struct Reader<'a> {
    bytes: &'a [u8],
    at: usize,
}

impl Reader<'_> {
    fn take<const N: usize>(&mut self) -> Option<[u8; N]> {
        let out = self.bytes.get(self.at..self.at + N)?.try_into().ok()?;
        self.at += N;
        Some(out)
    }
    fn u64(&mut self) -> Option<u64> {
        self.take().map(u64::from_le_bytes)
    }
    fn u32(&mut self) -> Option<u32> {
        self.take().map(u32::from_le_bytes)
    }
}

fn read_cache(r: &mut Reader, keep: u64) -> Option<Cache> {
    if r.u64()? != MAGIC {
        return None;
    }
    let mut cache = Cache { translated: r.u64()?, guest_insns: r.u64()?, hist: [[0; 3]; BUCKETS], hot: Vec::new() };
    for bucket in &mut cache.hist {
        for field in bucket {
            *field = r.u64()?;
        }
    }
    loop {
        let pc = r.u64()?;
        if pc == 0 {
            return Some(cache);
        }
        let (entries, taken, exit_pc) = (r.u64()?, [r.u64()?, r.u64()?], [r.u64()?, r.u64()?]);
        let (_host_bytes, _fpmode, n) = (r.u32()?, r.u32()?, r.u32()?);
        let words = (0..n).map(|_| r.u32()).collect::<Option<_>>()?;
        if entries < keep {
            continue;
        }
        cache.hot.push(BlockProfile { key: BlockKey { pc, words }, entries, taken, exit_pc });
    }
}

/// Reads the caches of a run, with the blocks entered at least `keep` times.
pub fn read_dir(dir: &Path, keep: u64) -> std::io::Result<Vec<Cache>> {
    let mut caches = Vec::new();
    for entry in std::fs::read_dir(dir)? {
        let bytes = std::fs::read(entry?.path())?;
        let mut r = Reader { bytes: &bytes, at: 0 };
        while r.at < bytes.len() {
            let at = r.at;
            caches.push(read_cache(&mut r, keep).ok_or_else(|| std::io::Error::other(format!("damaged profile record at {at}")))?);
        }
    }
    Ok(caches)
}

/// Sums the profiles of the same guest code over every cache.
pub fn merge(caches: &[Cache]) -> Vec<BlockProfile> {
    let mut all: HashMap<&BlockKey, BlockProfile> = HashMap::new();
    for b in caches.iter().flat_map(|c| &c.hot) {
        all.entry(&b.key)
            .and_modify(|m| {
                m.entries += b.entries;
                m.taken[0] += b.taken[0];
                m.taken[1] += b.taken[1];
            })
            .or_insert_with(|| b.clone());
    }
    let mut v: Vec<_> = all.into_values().collect();
    v.sort_by_key(|b| (std::cmp::Reverse(b.entries * b.key.words.len() as u64), b.key.pc));
    v
}

pub fn report(caches: &[Cache]) {
    let mut hist = [[0u64; 3]; BUCKETS];
    let (mut translated, mut insns) = (0, 0);
    for c in caches {
        translated += c.translated;
        insns += c.guest_insns;
        for (sum, h) in hist.iter_mut().zip(&c.hist) {
            for (s, x) in sum.iter_mut().zip(h) {
                *s += x;
            }
        }
    }
    println!("caches {} translated {translated} guest_insns {insns}", caches.len());
    println!("entries>=  blocks  share_of_blocks  share_of_guest_insns");
    let (mut blocks, mut covered) = (0, 0);
    for (k, h) in hist.iter().enumerate().rev().filter(|(_, h)| h[0] > 0) {
        blocks += h[0];
        covered += h[2];
        println!("{:>12} {blocks:>9} {:>8.3}% {:>8.3}%", 1u64 << k, 100.0 * blocks as f64 / translated as f64, 100.0 * covered as f64 / insns as f64);
    }
    let merged = merge(caches);
    let mut sum = 0;
    println!("distinct hot blocks {}", merged.len());
    for (i, b) in merged.iter().enumerate() {
        sum += b.entries * b.key.words.len() as u64;
        if i < 40 || (i + 1).is_power_of_two() {
            println!("{i:>6} pc={:#x} n={} entries={} cum={:.2}%", b.key.pc, b.key.words.len(), b.entries, 100.0 * sum as f64 / insns as f64);
        }
    }
}
