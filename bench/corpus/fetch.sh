#!/bin/sh
# fetch.sh CORPUS: the pinned XSH release binaries and sources of XSH and
# Crabc, each checked against its pin.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
. "$here/pins.sh"
C=$1
mkdir -p "$C/xsh-bin/aarch64" "$C/xsh-bin/x86_64"
get() { # url dest sha256
    curl -fsSL --retry 3 -o "$2" "$1"
    printf '%s  %s\n' "$3" "$2" | sha256sum -c - >/dev/null
}
for tool in xsh xsht; do
    for arch in aarch64 x86_64; do
        case $tool-$arch in
        xsh-aarch64) sum=$SHA256_XSH_AARCH64 ;;
        xsht-aarch64) sum=$SHA256_XSHT_AARCH64 ;;
        xsh-x86_64) sum=$SHA256_XSH_X86_64 ;;
        xsht-x86_64) sum=$SHA256_XSHT_X86_64 ;;
        esac
        get "$XSH_RELEASE_URL/$tool-release-$XSH_REV-$arch-linux-musl" "$C/xsh-bin/$arch/$tool" "$sum"
    done
done
chmod 755 "$C"/xsh-bin/*/*
src() { # url rev dest
    [ -d "$3/.git" ] || git clone -q --filter=blob:none "$1" "$3"
    git -C "$3" -c advice.detachedHead=false checkout -q "$2"
}
src "$XSH_SRC_URL" "$XSH_REV" "$C/xsh-src"
src "$CRABC_SRC_URL" "$CRABC_REV" "$C/crabc-src"
