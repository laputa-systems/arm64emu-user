#!/bin/sh
# rootfs.sh build CORPUS INPUTS: on an aarch64 host, export the pinned Alpine
# image with the corpus tools installed, and archive it with the Crabc test
# binaries. Both corpus jobs unpack these two archives.
# rootfs.sh unpack INPUTS CORPUS ROOTFS: unpack them as the invoking user and
# add that user to the rootfs.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
. "$here/pins.sh"
case $1 in
build)
    name=corpus-rootfs-$$
    remove() { docker rm -f "$name" > /dev/null 2>&1 || :; }
    trap remove EXIT
    trap 'remove; trap - EXIT INT; kill -INT $$' INT
    trap 'remove; trap - EXIT TERM; kill -TERM $$' TERM
    mkdir -p "$3"
    docker run --name "$name" -v "$here:/scripts:ro" "$ROOTFS_IMAGE" sh /scripts/rootfs-packages.sh
    docker export -o "$3/rootfs.tar" "$name"
    tar -cf "$3/crabc-bin.tar" -C "$2" crabc-bin
    ;;
unpack)
    D=$4
    mkdir -p "$D"
    tar -xpf "$2/crabc-bin.tar" -C "$3"
    tar -xpf "$2/rootfs.tar" -C "$D" --no-same-owner --exclude='dev/*' --exclude=.dockerenv --exclude=scripts
    u=$(id -u)
    g=$(id -g)
    printf 'fleet:x:%s:%s:fleet:/home/fleet:/bin/sh\n' "$u" "$g" >> "$D/etc/passwd"
    printf 'fleet:x:%s:\n' "$g" >> "$D/etc/group"
    mkdir -p "$D/home/fleet"
    printf '127.0.0.1 localhost corpus\n::1 localhost\n' > "$D/etc/hosts"
    printf 'corpus\n' > "$D/etc/hostname"
    printf 'nameserver 127.0.0.53\n' > "$D/etc/resolv.conf"
    ;;
*)
    echo "rootfs.sh: unknown command $1" >&2
    exit 2
    ;;
esac
