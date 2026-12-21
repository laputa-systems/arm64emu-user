# Pinned inputs of the fleet corpus (sourced by the scripts beside it).
XSH_REV=2c2d92ae5abc81c2e9e00796193e5fa0a4efe237
XSH_RELEASE_URL=https://github.com/laputa-systems/xsh/releases/download/release-$XSH_REV
XSH_SRC_URL=https://github.com/laputa-systems/xsh
SHA256_XSH_AARCH64=a7090c2343ccf5e9561aeec767d6a17897f8a03bef1884839748ff5ef897335b
SHA256_XSHT_AARCH64=794928b29344f7ae5398c5752a767e8b118a0841ff1e1adf75a426dcd3fb7265
SHA256_XSHT_X86_64=59b48bd2e1e2853a4852dbaa6086a09f2b6be74610b172a43ef137307c2f5b53
CRABC_REV=4162c56dd6e9c39d2d141c69a0ea902a70cfbdd3
CRABC_SRC_URL=https://github.com/joshuarli/crabc
ALPINE_MINIROOTFS_URL=https://dl-cdn.alpinelinux.org/alpine/v3.25/releases/aarch64/alpine-minirootfs-3.25.1-aarch64.tar.gz
SHA256_ALPINE_MINIROOTFS=ec3045bc27d4fdb0a6f4405f7f8a71058477832225c03f853f062e949d442964
# XSH tests that sync whole filesystems: their time is the host's dirty-page
# backlog, not the program under test.
XSH_EXCLUDE='test-uu-sync\.xsh::test_uu_sync_sync_(default|fs)|gnu_misc_sync'
ALPINE_IMAGE=alpine:3.22@sha256:49340b346798875b5592e5d420241f2f9cfba5f47e62ebb1446a1b34734e898f
