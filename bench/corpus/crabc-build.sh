#!/bin/sh
# crabc-build.sh CORPUS: run inside an Alpine aarch64 container. Builds the
# crabc-rs test binaries statically against musl and copies each to
# CORPUS/crabc-bin/tests_<name>.rs, the name the runners report under.
set -eu
C=$1
apk add -q --no-cache build-base curl git
curl -fsSL --retry 3 https://sh.rustup.rs -o /tmp/rustup.sh
sh /tmp/rustup.sh -y -q --profile minimal --default-toolchain none
. "$HOME/.cargo/env"
cd "$C/crabc-src"
export CARGO_TARGET_AARCH64_UNKNOWN_LINUX_MUSL_RUSTFLAGS='-C link-dead-code -C target-feature=+crt-static'
cargo test --locked -p crabc-rs --no-run --target aarch64-unknown-linux-musl \
    --message-format=json > /tmp/build.json
mkdir -p "$C/crabc-bin"
sed -n 's/.*"kind":\["test"\],"crate_types":\["bin"\],"name":"\([^"]*\)".*"executable":"\([^"]*\)".*/\1 \2/p' /tmp/build.json |
while read -r name exe; do
    cp "$exe" "$C/crabc-bin/tests_$name.rs"
done
ls "$C/crabc-bin" | wc -l
