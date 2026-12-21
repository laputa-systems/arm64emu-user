#!/bin/sh
# rootfs.sh DEST: the pinned Alpine aarch64 minirootfs with the invoking user
# and group added, a home directory and the host's resolver.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
. "$here/pins.sh"
D=$1
mkdir -p "$D"
tgz="$D.tar.gz"
curl -fsSL --retry 3 -o "$tgz" "$ALPINE_MINIROOTFS_URL"
printf '%s  %s\n' "$SHA256_ALPINE_MINIROOTFS" "$tgz" | sha256sum -c - >/dev/null
tar -xzf "$tgz" -C "$D"
rm -f "$tgz"
u=$(id -u); g=$(id -g)
printf 'fleet:x:%s:%s:fleet:/home/fleet:/bin/sh\n' "$u" "$g" >> "$D/etc/passwd"
printf 'fleet:x:%s:\n' "$g" >> "$D/etc/group"
mkdir -p "$D/home/fleet"
cp /etc/resolv.conf "$D/etc/resolv.conf" 2>/dev/null || :
