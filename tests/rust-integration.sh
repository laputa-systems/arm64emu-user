#!/bin/sh
set -eu
test_dir=$(dirname "$0")
cd "$test_dir/.."
candidate=${1:-./arm64chroot-rust}
mkdir -p .work/tmp
work=$(mktemp -d "$PWD/.work/tmp/rust-integration.XXXXXX")
trap 'rm -rf "$work"' EXIT
interrupted() {
    trap - EXIT INT TERM HUP QUIT
    rm -rf "$work"
    printf 'interrupted\n' >&2
    kill -s "$1" "$$"
}
trap 'interrupted INT' INT
trap 'interrupted TERM' TERM
trap 'interrupted HUP' HUP
trap 'interrupted QUIT' QUIT
clang --target=aarch64-linux-musl -fuse-ld=lld -nostdlib -static \
    tests/asm/predec.S -o "$work/predec"
guest="$work/predec"
timeout -k 5 60 qemu-aarch64 "$guest" > "$work/expected"
timeout -k 5 60 ./arm64chroot / "$guest" > "$work/c-reference"
cmp "$work/expected" "$work/c-reference"
timeout -k 5 60 "$candidate" / "$guest" > "$work/predecode"
cmp "$work/expected" "$work/predecode"
timeout -k 5 60 "$candidate" --no-predecode / "$guest" > "$work/interpreter"
cmp "$work/expected" "$work/interpreter"
timeout -k 5 60 "$candidate" --jit / "$guest" > "$work/jit"
cmp "$work/expected" "$work/jit"
