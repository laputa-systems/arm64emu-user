#!/bin/sh
# fetch.sh CORPUS [compare]. The merge job reads saved results with host XSH.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
. "$here/pins.sh"
case $#:${2-} in
    1:|2:compare) ;;
    *) echo 'usage: fetch.sh CORPUS [compare]' >&2; exit 2 ;;
esac
C=$1
get() { # tool arch sha256
    mkdir -p "$C/xsh-bin/$2"
    dest="$C/xsh-bin/$2/$1"
    curl -fsSL --retry 3 -o "$dest" "$XSH_RELEASE_URL/$1-release-$XSH_REV-$2-linux-musl"
    printf '%s  %s\n' "$3" "$dest" | sha256sum -c - >/dev/null
    chmod 755 "$dest"
}
get xsh x86_64 "$SHA256_XSH_X86_64"
if [ "${2-}" = compare ]; then exit 0; fi
get xsht x86_64 "$SHA256_XSHT_X86_64"
get xsh aarch64 "$SHA256_XSH_AARCH64"
get xsht aarch64 "$SHA256_XSHT_AARCH64"

src() { # url rev dest
    [ -d "$3/.git" ] || git clone -q --filter=blob:none "$1" "$3"
    git -C "$3" -c advice.detachedHead=false checkout -q "$2"
}
src "$XSH_SRC_URL" "$XSH_REV" "$C/xsh-src"
src "$CRABC_SRC_URL" "$CRABC_REV" "$C/crabc-src"
