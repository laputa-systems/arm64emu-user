#!/bin/sh
# crabc-build.sh CORPUS OWNER: run inside an Alpine aarch64 container. Builds
# the crabc-rs test binaries statically against musl, copies each to
# CORPUS/crabc-bin/tests_<name>.rs (the name the runners report under) and
# gives CORPUS to OWNER (uid:gid).
set -eu
C=$1 owner=$2
apk add -q --no-cache build-base git jq rustup
rustup-init -y -q --profile minimal --default-toolchain none
. "$HOME/.cargo/env"
cd "$C/crabc-src"
export CARGO_TARGET_DIR=/tmp/target
export CARGO_TARGET_AARCH64_UNKNOWN_LINUX_MUSL_RUSTFLAGS='-C link-dead-code -C target-feature=+crt-static'
cargo test --locked -p crabc-rs --no-run --target aarch64-unknown-linux-musl \
    --message-format=json > /tmp/build.json
jq -r 'select(.reason == "compiler-artifact" and .target.kind == ["test"] and .executable != null)
       | "\(.target.name) \(.executable)"' /tmp/build.json > /tmp/tests.txt
mkdir -p "$C/crabc-bin"
while read -r name exe; do
    cp "$exe" "$C/crabc-bin/tests_$name.rs"
done < /tmp/tests.txt
chmod 755 "$C"/crabc-bin/*
n=$(wc -l < /tmp/tests.txt)
[ "$n" -gt 0 ] || { echo "crabc-build: cargo reported no test binaries" >&2; exit 1; }
chown -R "$owner" "$C"
echo "crabc test binaries: $n"
