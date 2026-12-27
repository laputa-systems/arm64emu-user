use arm64emu_core::{add_sub_immediate, add_with_carry, decode_bitmasks, ArithmeticResult, BitMasks, RegisterWidth};
use std::process::Command;

#[test]
fn all_bitmask_encodings_match_the_c_reference() {
    let oracle = std::env::var_os("ARM64EMU_C_ORACLE").expect("run tests/rust-core.sh");
    let output = Command::new(oracle).output().expect("run C reference");
    assert!(output.status.success());
    let stdout = String::from_utf8(output.stdout).unwrap();
    let mut lines = stdout.lines();
    for width in [RegisterWidth::W32, RegisterWidth::W64] {
        for n in [false, true] {
            for imms in 0..64 {
                for immr in 0..64 {
                    let mut fields = lines.next().unwrap().split_whitespace();
                    let valid = match fields.next().unwrap() {
                        "0" => false,
                        "1" => true,
                        value => panic!("invalid reference status {value}"),
                    };
                    let write = u64::from_str_radix(fields.next().unwrap(), 16).unwrap();
                    let top = u64::from_str_radix(fields.next().unwrap(), 16).unwrap();
                    assert_eq!(fields.next(), None);
                    let expected = valid.then_some(BitMasks { write, top });
                    assert_eq!(decode_bitmasks(n, imms, immr, width), expected,
                               "width={width:?} n={n} imms={imms} immr={immr}");
                }
            }
        }
    }
    assert_eq!(lines.next(), None);
}

#[test]
fn arithmetic_boundaries_match_the_c_reference() {
    let oracle = std::env::var_os("ARM64EMU_C_ORACLE").expect("run tests/rust-core.sh");
    let output = Command::new(oracle).arg("arithmetic").output().expect("run C reference");
    assert!(output.status.success());
    let stdout = String::from_utf8(output.stdout).unwrap();
    let mut count = 0;
    for line in stdout.lines() {
        let mut fields = line.split_whitespace();
        let width = match fields.next().unwrap() {
            "0" => RegisterWidth::W32,
            "1" => RegisterWidth::W64,
            value => panic!("invalid reference width {value}"),
        };
        let carry = match fields.next().unwrap() {
            "0" => false,
            "1" => true,
            value => panic!("invalid reference carry {value}"),
        };
        let mut hex = || u64::from_str_radix(fields.next().unwrap(), 16).unwrap();
        let x = hex();
        let y = hex();
        let result = hex();
        let flags = hex() as u32;
        assert_eq!(fields.next(), None);
        assert_eq!(add_with_carry(x, y, carry, width), ArithmeticResult { result, flags },
                   "width={width:?} carry={carry} x={x:x} y={y:x}");
        count += 1;
    }
    assert_eq!(count, 16_868);
}

#[test]
fn add_sub_immediate_matches_the_c_reference() {
    let oracle = std::env::var_os("ARM64EMU_C_ORACLE").expect("run tests/rust-core.sh");
    let output = Command::new(oracle).arg("immediate").output().expect("run C reference");
    assert!(output.status.success());
    let stdout = String::from_utf8(output.stdout).unwrap();
    let mut count = 0;
    for line in stdout.lines() {
        let mut fields = line.split_whitespace();
        let insn = u32::from_str_radix(fields.next().unwrap(), 16).unwrap();
        let source = u64::from_str_radix(fields.next().unwrap(), 16).unwrap();
        let result = u64::from_str_radix(fields.next().unwrap(), 16).unwrap();
        let flags = u32::from_str_radix(fields.next().unwrap(), 16).unwrap();
        assert_eq!(fields.next(), None);
        assert_eq!(add_sub_immediate(insn, source), ArithmeticResult { result, flags },
                   "insn={insn:x} source={source:x}");
        count += 1;
    }
    assert_eq!(count, 512);
}
