//! Retained AArch64 instruction decoding primitives.
//!
//! ```
//! use arm64emu_core::{decode_bitmasks, RegisterWidth};
//!
//! let masks = decode_bitmasks(false, 0, 0, RegisterWidth::W64);
//! assert_eq!(masks.map(|m| m.write), Some(0x0000_0001_0000_0001));
//! ```
#![forbid(unsafe_code)]

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum RegisterWidth {
    W32,
    W64,
}

#[derive(Debug, PartialEq, Eq)]
/// Masks used by logical-immediate and bitfield instructions.
pub struct BitMasks {
    pub write: u64,
    pub top: u64,
}

/// Decode the six-bit immediate fields, returning `None` for rejected encodings.
///
/// # Panics
/// Panics if either immediate field exceeds six bits.
pub fn decode_bitmasks(n: bool, imms: u8, immr: u8, width: RegisterWidth) -> Option<BitMasks> {
    assert!(imms < 64 && immr < 64, "immediate fields must fit six bits");
    if n && width == RegisterWidth::W32 {
        return None;
    }
    let nimms = (u32::from(n) << 6) | (u32::from(!imms) & 63);
    if nimms < 2 {
        return None;
    }
    let len = 31 - nimms.leading_zeros();
    let levels = (1_u32 << len) - 1;
    let s = u32::from(imms) & levels;
    let r = u32::from(immr) & levels;
    let element_width = 1_u32 << len;
    let ones = |bits: u32| u64::MAX >> (64 - bits);
    let element_mask = ones(element_width);
    let element = ones(s + 1);
    let rotated = if r == 0 {
        element
    } else {
        ((element >> r) | (element << (element_width - r))) & element_mask
    };
    let top_element = ones(((s.wrapping_sub(r)) & levels) + 1);
    let mut write = 0;
    let mut top = 0;
    for offset in (0..64).step_by(element_width as usize) {
        write |= rotated << offset;
        top |= top_element << offset;
    }
    if width == RegisterWidth::W32 {
        write &= u64::from(u32::MAX);
        top &= u64::from(u32::MAX);
    }
    Some(BitMasks { write, top })
}
