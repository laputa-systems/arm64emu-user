use arm64emu_core::{add_with_carry, decode_bitmasks, RegisterWidth};

#[repr(C)]
pub struct Masks {
    write: u64,
    top: u64,
    valid: u64,
}

#[repr(C)]
pub struct Arithmetic {
    result: u64,
    flags: u64,
}

fn width(is64: u32) -> RegisterWidth {
    if is64 == 0 { RegisterWidth::W32 } else { RegisterWidth::W64 }
}

#[unsafe(no_mangle)]
/// C ABI entry point; immediates outside the six-bit encoding are invalid.
pub extern "C" fn arm64emu_bitmasks(n: u32, imms: u32, immr: u32, is64: u32) -> Masks {
    if imms >= 64 || immr >= 64 {
        return Masks { write: 0, top: 0, valid: 0 };
    }
    match decode_bitmasks(n != 0, imms as u8, immr as u8, width(is64)) {
        Some(masks) => Masks { write: masks.write, top: masks.top, valid: 1 },
        None => Masks { write: 0, top: 0, valid: 0 },
    }
}

#[unsafe(no_mangle)]
/// C ABI entry point for addition and its NZCV flags.
pub extern "C" fn arm64emu_add_with_carry(x: u64, y: u64, carry: u32, is64: u32) -> Arithmetic {
    let value = add_with_carry(x, y, carry != 0, width(is64));
    Arithmetic { result: value.result, flags: u64::from(value.flags) }
}
