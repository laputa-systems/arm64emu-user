#!/bin/sh
# rootfs.sh build TAR: on an aarch64 host, export the pinned Alpine image with
# the corpus tools installed. Both corpus jobs unpack this one archive.
# rootfs.sh unpack TAR DEST: unpack it as the invoking user and add that user.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
. "$here/pins.sh"
case $1 in
build)
    name=corpus-rootfs-$$
    trap 'docker rm -f "$name" > /dev/null 2>&1' 0
    docker run --name "$name" -v "$here:/scripts:ro" "$ROOTFS_IMAGE" sh /scripts/rootfs-packages.sh
    docker export -o "$2" "$name"
    ;;
unpack)
    D=$3
    mkdir -p "$D"
    tar -xpf "$2" -C "$D" --no-same-owner --exclude='dev/*' --exclude=.dockerenv --exclude=scripts
    u=$(id -u); g=$(id -g)
    printf 'fleet:x:%s:%s:fleet:/home/fleet:/bin/sh\n' "$u" "$g" >> "$D/etc/passwd"
    printf 'fleet:x:%s:\n' "$g" >> "$D/etc/group"
    mkdir -p "$D/home/fleet"
    printf '127.0.0.1 localhost corpus\n::1 localhost\n' > "$D/etc/hosts"
    printf 'corpus\n' > "$D/etc/hostname"
    printf 'nameserver 127.0.0.53\n' > "$D/etc/resolv.conf"
    ;;
esac
