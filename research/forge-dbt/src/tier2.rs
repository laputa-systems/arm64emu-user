//! The file of compiled regions that an emulator built with -DA64_TIER2
//! installs (tier2_lookup in src/jit/jit.c).
//!
//! u64 magic, slots; then slots x { u64 pc, offset }, open addressed; then per
//! region, 8-aligned: u32 ranges, words, code bytes, entry, epilogue sites,
//! chain sites; ranges x { u64 pc, words }; the words; the epilogue sites;
//! padding; chain sites x { u64 pc, site | id site << 32 }; the code.

use crate::image::Image;
use crate::region::Region;

const MAGIC: u64 = 0x3252_4549_5434_3641;

pub fn write(path: &str, regions: &[(Region, Image)]) -> std::io::Result<()> {
    let slots = (regions.len() * 2 + 1).next_power_of_two();
    let mut table = vec![[0u64; 2]; slots];
    let mut body: Vec<u8> = Vec::new();
    let start = 16 + 16 * slots;
    for (r, image) in regions {
        body.resize(body.len().next_multiple_of(8), 0);
        let mut i = ((r.pc >> 2).wrapping_mul(0x9e37_79b9_7f4a_7c15) >> 32) as usize & (slots - 1);
        while table[i][0] != 0 {
            i = (i + 1) & (slots - 1);
        }
        table[i] = [r.pc, (start + body.len()) as u64];
        let words: Vec<u32> = r.parts.iter().flat_map(|p| p.ir.words.iter().copied()).collect();
        for v in [r.parts.len(), words.len(), image.code.len(), image.entry as usize, image.epilogue.len(), image.chains.len()] {
            body.extend((v as u32).to_le_bytes());
        }
        for p in &r.parts {
            body.extend(p.ir.pc.to_le_bytes());
            body.extend((p.ir.words.len() as u64).to_le_bytes());
        }
        for w in words.iter().chain(&image.epilogue) {
            body.extend(w.to_le_bytes());
        }
        body.resize(body.len().next_multiple_of(8), 0);
        for c in &image.chains {
            body.extend(c.pc.to_le_bytes());
            body.extend((c.at as u64 | (c.id_at as u64) << 32).to_le_bytes());
        }
        body.extend(&image.code);
    }
    let mut out = Vec::with_capacity(start + body.len());
    out.extend(MAGIC.to_le_bytes());
    out.extend((slots as u64).to_le_bytes());
    for v in table.iter().flatten() {
        out.extend(v.to_le_bytes());
    }
    out.extend(body);
    std::fs::write(path, out)
}
