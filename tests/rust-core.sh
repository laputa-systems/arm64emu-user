#!/bin/sh
set -eu
test_dir=$(dirname "$0")
cd "$test_dir/.."
mkdir -p .work/tmp/rust-core
cc -std=gnu11 -O2 -ffunction-sections -fdata-sections -Isrc -Isrc/core \
    rust-core/tests/reference.c -Wl,--gc-sections -o .work/tmp/rust-core/reference
ARM64EMU_C_ORACLE="$PWD/.work/tmp/rust-core/reference" \
    CARGO_TARGET_DIR="$PWD/.work/tmp/rust-core/target" \
    cargo test --manifest-path rust-core/Cargo.toml
