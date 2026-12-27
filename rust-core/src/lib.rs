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
pub struct ArithmeticResult {
    pub result: u64,
    pub flags: u32,
}

/// Add two register values and a carry, producing the result and NZCV bits.
pub fn add_with_carry(x: u64, y: u64, carry: bool, width: RegisterWidth) -> ArithmeticResult {
    let bits = match width { RegisterWidth::W32 => 32, RegisterWidth::W64 => 64 };
    let mask = u64::MAX >> (64 - bits);
    let x = x & mask;
    let y = y & mask;
    let sum = u128::from(x) + u128::from(y) + u128::from(carry);
    let result = sum as u64 & mask;
    let n = (result >> (bits - 1)) as u32;
    let z = u32::from(result == 0);
    let c = ((sum >> bits) & 1) as u32;
    let v = ((!(x ^ y) & (x ^ result)) >> (bits - 1)) as u32 & 1;
    ArithmeticResult { result, flags: (n << 31) | (z << 30) | (c << 29) | (v << 28) }
}

/// Execute an add/subtract immediate instruction on its source register value.
pub fn add_sub_immediate(insn: u32, source: u64) -> ArithmeticResult {
    let width = if insn >> 31 != 0 { RegisterWidth::W64 } else { RegisterWidth::W32 };
    let subtract = insn & (1 << 30) != 0;
    let immediate = u64::from((insn >> 10) & 0xfff) << if insn & (1 << 22) != 0 { 12 } else { 0 };
    add_with_carry(source, if subtract { !immediate } else { immediate }, subtract, width)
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
