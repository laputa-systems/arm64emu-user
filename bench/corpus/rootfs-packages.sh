#!/bin/sh
# rootfs-packages.sh: run inside the pinned Alpine aarch64 image. Installs the
# corpus tools (git, strace, bash, zip, perl, python3, tzdata, acl, attr, make,
# GNU coreutils, findutils, diffutils and gzip, all of util-linux, e2fsprogs's
# filefrag) with every dependency pinned.
set -eu
key=/etc/apk/keys/stuff-078fd572.rsa.pub
wget -qO "$key" https://mirror.17166969.xyz/current/alpine/keys/stuff-078fd572.rsa.pub
echo "720a05ea4b6dbac75d19bb8fd9540e5083a429f0023aeb2bb08f19f97a1eb8dd  $key" | sha256sum -c -
apk add --no-cache \
    --repository=https://mirror.17166969.xyz/current/alpine/v3.24/main \
    --repository=https://mirror.17166969.xyz/current/alpine/v3.24/community \
    acl-libs=2.3.2-r1 acl=2.3.2-r1 agetty=2.42.3-r1 attr=2.5.2-r2 bash=5.3.9-r1 \
    blkid=2.42.3-r1 brotli-libs=1.2.1-r0 c-ares=1.34.9-r0 cfdisk=2.42.3-r1 \
    coreutils-env=9.11-r0 coreutils-fmt=9.11-r0 coreutils-sha512sum=9.11-r0 \
    coreutils=9.11-r0 diffutils=3.12-r0 dmesg=2.42.3-r1 e2fsprogs-extra=1.47.4-r0 \
    e2fsprogs-libs=1.47.4-r0 e2fsprogs=1.47.4-r0 findmnt=2.42.3-r1 findutils=4.10.0-r1 \
    flock=2.42.3-r1 fstrim=2.42.3-r1 gdbm=1.26-r0 git-init-template=2.54.1-r0 \
    git-perl=2.54.1-r0 git=2.54.1-r0 gzip=1.15-r0 hexdump=2.42.3-r1 less=702-r0 \
    libattr=2.5.2-r2 libblkid=2.42.3-r1 libbz2=1.0.8-r6 libcap-ng=0.8.5-r2 \
    libcom_err=1.47.4-r0 libcurl=8.23.0-r0 libdw=0.195-r0 libeconf=0.8.3-r0 libelf=0.195-r0 \
    libexpat=2.11.0-r0 libfdisk=2.42.3-r1 libffi=3.8.3-r0 libgcc=15.2.0-r5 libidn2=2.3.8-r0 \
    libmount=2.42.3-r1 libncursesw=6.6_p20260516-r0 libpanelw=6.6_p20260516-r0 \
    libpsl=0.21.5-r3 libsmartcols=2.42.3-r1 libstdc++=15.2.0-r5 libunistring=1.4.2-r0 \
    libuuid=2.42.3-r1 linux-pam=1.7.1-r2 logger=2.42.3-r1 losetup=2.42.3-r1 lsblk=2.42.3-r1 \
    lscpu=2.42.3-r1 make=4.4.1-r4 mcookie=2.42.3-r1 mount=2.42.3-r1 mpdecimal=4.0.1-r0 \
    musl-fts=1.2.7-r7 ncurses-terminfo-base=6.6_p20260516-r0 nghttp2-libs=1.70.0-r0 \
    partx=2.42.3-r1 pcre2=10.49-r0 perl-error=0.17030-r0 perl-git=2.54.1-r0 perl=5.42.3-r0 \
    pyc=3.14.11-r0 python3-ndbm=3.14.10-r3 python3-pyc=3.14.10-r2 \
    python3-pycache-pyc0=3.14.10-r2 python3=3.14.10-r2 readline=8.3.3-r1 runuser=2.42.3-r1 \
    setarch=2.42.3-r1 setpriv=2.42.3-r1 sfdisk=2.42.3-r1 skalibs-libs=2.15.0.0-r0 \
    sqlite-libs=3.54.1-r1 strace=6.19-r1 tzdata=2026f-r0 umount=2.42.3-r1 unzip=6.0-r16 \
    util-linux-misc=2.42.3-r1 util-linux=2.42.3-r1 utmps-libs=0.1.3.3-r0 uuidgen=2.42.3-r1 \
    wipefs=2.42.3-r1 xz-libs=5.8.5-r0 zip=3.0-r13 zstd-libs=1.6.0-r1
