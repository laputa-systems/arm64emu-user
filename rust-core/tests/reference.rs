use arm64emu_core::{decode_bitmasks, BitMasks, RegisterWidth};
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
