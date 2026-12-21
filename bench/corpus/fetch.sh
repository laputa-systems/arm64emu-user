#!/bin/sh
# fetch.sh CORPUS: the pinned XSH release binaries and sources of XSH and
# Crabc, each checked against its pin.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
. "$here/pins.sh"
C=$1
mkdir -p "$C/xsh-bin"
get() { # url dest sha256
    curl -fsSL --retry 3 -o "$2" "$1"
    printf '%s  %s\n' "$3" "$2" | sha256sum -c - >/dev/null
}
get "$XSH_RELEASE_URL/xsh-release-$XSH_REV-aarch64-linux-musl" "$C/xsh-bin/xsh.a64" "$SHA256_XSH_AARCH64"
get "$XSH_RELEASE_URL/xsht-release-$XSH_REV-aarch64-linux-musl" "$C/xsh-bin/xsht.a64" "$SHA256_XSHT_AARCH64"
get "$XSH_RELEASE_URL/xsht-release-$XSH_REV-x86_64-linux-musl" "$C/xsh-bin/xsht.x64" "$SHA256_XSHT_X86_64"
chmod +x "$C"/xsh-bin/*
src() { # url rev dest
    [ -d "$3/.git" ] || git clone -q --filter=blob:none "$1" "$3"
    git -C "$3" -c advice.detachedHead=false checkout -q "$2"
}
src "$XSH_SRC_URL" "$XSH_REV" "$C/xsh-src"
src "$CRABC_SRC_URL" "$CRABC_REV" "$C/crabc-src"
