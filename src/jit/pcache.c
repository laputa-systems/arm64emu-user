/* SPDX-License-Identifier: Apache-2.0 */
/* Persistent translation cache: see pcache.h and docs/jit.md.
 *
 * Trust model: the cache directory is trusted only as far as the kernel's
 * permissions make it so. It must be owned by the emulator's effective uid and
 * not writable by group or others, and so must each segment; anything else is
 * refused. Checksums catch truncation and corruption, not forgery: a process
 * able to write this uid's cache can already run code as this uid. Entries
 * are copied out of the mapping before they are checked, and every size and
 * offset is bounded before use. A segment is mapped, not copied: its size is
 * validated before the mapping, and the emulator itself never truncates or
 * rewrites one (it renames new files in and unlinks old ones), so a SIGBUS
 * needs the owner to truncate a published segment under a running process. */
#if defined(__x86_64__)

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include "machine.h"
#include "startprof.h"
#include "pcache.h"

#define PC_VERSION    1u
#define PC_MAX_SEGS   16
#define PC_MERGE_AT   4
#define PC_FILE_MAX   (1ull << 30)
#define PC_PART_MAX   (256ull << 20)
#define PC_REC_CAP    (128ull << 20)
#define PC_ROOT_MAX   (1ull << 30)
#define PC_TOUCH_AFTER 3600
#define PC_TMP_AGE    3600
#define PC_EVICT_MAX  65536
#define PC_SEEN_BITS  21

typedef struct {
    u64 csum;
    u64 pc;
    u64 exit_pc[2];
    u32 ninsns, code_len;
    u32 exit_off[2];
    u32 nreloc, nfix;
    u8  fpmode, pad[7];
} PCEnt;

typedef struct {
    char magic[8];
    u32  version, hdr_bytes;
    u64  key, image;
    u32  nentries, table_size;
    u64  total_size;
    u64  csum;
} PCHdr;

_Static_assert(sizeof(PCEnt) == 64 && sizeof(PCHdr) == 56, "on-disk layout");

typedef struct {
    const u8 *base;
    size_t size;
    const u32 *table;
    u32 table_size;
    char name[40];
} PCSeg;

enum { ENV_UNPARSED, ENV_ON, ENV_OFF };
enum { ST_IDLE, ST_LOADING, ST_READY, ST_FAILED };

static struct {
    int env_state, verify, stats, st;
    char root[PATH_MAX];
    int img_valid;
    u64 image, lo[2], hi[2], key;
    PCSeg segs[PC_MAX_SEGS];
    int nsegs;
    u64 seg_bytes;
    u8 *rec;
    size_t rec_len;
    int rec_lock;
    u64 hits, misses, stale, corrupt, recorded, skipped, segs_bad, loaded_ent;
    u64 load_ns, write_ns, wrote_bytes, wrote_ents, lookup_ns, install_ns;
    int warned;
    u64 root_max, evicted;
    u64 *seen;
    u32 nseen;
    char rootfs[PATH_MAX];
} g;

static const u64 K1 = 0x9E3779B97F4A7C15ull, K2 = 0xC2B2AE3D27D4EB4Full;

static inline u64 rotl(u64 x, int r) { return (x << r) | (x >> (64 - r)); }

static u64 pc_hash(const void *p, size_t n, u64 seed) {
    const u8 *b = p;
    u64 a = seed ^ K1, c = seed + K2, d = seed ^ 0x165667B19E3779F9ull, e = seed - K1;
    while (n >= 32) {
        u64 w[4];
        memcpy(w, b, 32);
        a = rotl(a ^ (w[0] * K2), 31) * K1;
        c = rotl(c ^ (w[1] * K2), 31) * K1;
        d = rotl(d ^ (w[2] * K2), 31) * K1;
        e = rotl(e ^ (w[3] * K2), 31) * K1;
        b += 32; n -= 32;
    }
    while (n >= 8) {
        u64 w;
        memcpy(&w, b, 8);
        a = rotl(a ^ (w * K2), 27) * K1;
        b += 8; n -= 8;
    }
    u64 h = rotl(a, 1) + rotl(c, 7) + rotl(d, 12) + rotl(e, 18);
    h ^= h >> 33; h *= K2; h ^= h >> 29; h *= K1; h ^= h >> 32;
    return h;
}

static inline u32 pc_slot(u64 pc) { return (u32)(((pc >> 2) * K1) >> 32); }
static inline u64 al8(u64 n) { return (n + 7) & ~7ull; }
static inline void stat_add(u64 *c, u64 n) { __atomic_add_fetch(c, n, __ATOMIC_RELAXED); }

/* Size of an entry, or 0 if its header is not one this reader accepts. */
static u64 ent_size(const PCEnt *e) {
    if (e->ninsns < 1 || e->ninsns > JIT_MAX_BLOCK_INSNS) return 0;
    if (e->code_len < 1 || e->code_len > JIT_BLOCK_MAX_BYTES) return 0;
    if (e->nreloc > JIT_RELOC_MAX || e->nfix > PCACHE_FIX_MAX) return 0;
    if (e->pc & 3) return 0;
    for (int s = 0; s < 2; s++)
        if (e->exit_pc[s] != ~0ull ? (u64)e->exit_off[s] + 10 > e->code_len
                                   : e->exit_off[s] != 0)
            return 0;
    return sizeof(PCEnt) + al8(4ull * (e->nreloc + 2ull * e->nfix)) +
           al8(e->code_len) + al8(4ull * e->ninsns);
}

static const u32 *ent_reloc(const u8 *e) { return (const u32 *)(e + sizeof(PCEnt)); }
static const u32 *ent_fix(const PCEnt *h, const u8 *e) { return ent_reloc(e) + h->nreloc; }
static const u8 *ent_code(const PCEnt *h, const u8 *e) {
    return e + sizeof(PCEnt) + al8(4ull * (h->nreloc + 2ull * h->nfix));
}
static const u8 *ent_words(const PCEnt *h, const u8 *e) {
    return ent_code(h, e) + al8(h->code_len);
}

/* Structure checks that do not need the guest: offsets inside the code. */
static int ent_sane(const PCEnt *h, const u8 *e) {
    const u32 *r = ent_reloc(e), *f = ent_fix(h, e);
    for (u32 i = 0; i < h->nreloc; i++) {
        if ((r[i] & 3) > JREL_EID1 || (u64)(r[i] >> 2) + 4 > h->code_len) return 0;
    }
    for (u32 i = 0; i < h->nfix; i++)
        if (f[2 * i] > f[2 * i + 1] || f[2 * i + 1] > h->code_len) return 0;
    return 1;
}

static u64 ent_csum(const u8 *e, u64 size) { return pc_hash(e + 8, size - 8, g.key); }

static void warn_once(const char *what, const char *detail) {
    if (__atomic_exchange_n(&g.warned, 1, __ATOMIC_RELAXED)) return;
    fprintf(stderr, "arm64chroot: persistent translation cache disabled: %s (%s)\n",
            what, detail);
}

static int trusted(const struct stat *st, int dir) {
    return (dir ? S_ISDIR(st->st_mode) : S_ISREG(st->st_mode)) &&
           st->st_uid == geteuid() && !(st->st_mode & (S_IWGRP | S_IWOTH));
}

/* ---- configuration ---- */

static void env_parse(void) {
    const char *d = getenv("A64_PCACHE");
    if (!d || !*d || !strcmp(d, "0") || getenv("A64_JIT_DUMP") ||
        strlen(d) >= sizeof g.root) {
        g.env_state = ENV_OFF;
        return;
    }
    if (d[0] != '/') {
        warn_once("A64_PCACHE must be an absolute path", d);
        g.env_state = ENV_OFF;
        return;
    }
    strcpy(g.root, d);
    const char *v = getenv("A64_PCACHE_VERIFY");
    g.verify = v && *v && strcmp(v, "0");
    const char *mb = getenv("A64_PCACHE_MAX_BYTES");
    char *end;
    unsigned long long n = mb ? strtoull(mb, &end, 10) : 0;
    g.root_max = mb && *mb && !*end && n ? n : PC_ROOT_MAX;
    const char *s = getenv("A64_PCACHE_STATS");
    g.stats = s && *s && strcmp(s, "0");
    g.env_state = ENV_ON;
}

int pcache_verify(void) { return g.verify; }

static int build_key(void) {
    int fd = open("/proc/self/exe", O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    struct stat st;
    void *m = MAP_FAILED;
    if (fstat(fd, &st) == 0 && st.st_size > 0)
        m = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (m == MAP_FAILED) return -1;
    size_t n = (size_t)st.st_size, whole = n & ~7ull;
    u64 tail = 0;
    memcpy(&tail, (const u8 *)m + whole, n - whole);
    u64 id = pc_hash(m, whole, tail ^ n);
    munmap(m, n);
    const char *knob[] = {getenv("A64_JIT_PDMAX"), getenv("A64_JIT_SLOWMEM"),
                          getenv("A64_JIT_SSE")};
    char buf[256] = {0};
    snprintf(buf, sizeof buf, "pcache%u|%llx|%llx|%u|%u|%s|%s|%s", PC_VERSION,
             (unsigned long long)id, (unsigned long long)be_codegen_caps(),
             JIT_MAX_BLOCK_INSNS, JIT_BLOCK_MAX_BYTES,
             knob[0] ? knob[0] : "-", knob[1] ? knob[1] : "-", knob[2] ? knob[2] : "-");
    g.key = pc_hash(buf, al8(strlen(buf)), 0);
    return 0;
}

/* The cache root as an open fd checked against the trust model, or -1.
 * Caller holds an fd window. */
static int open_root(int create) {
    if (create) mkdir(g.root, 0700);
    int rfd = open(g.root, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (rfd < 0) {
        if (errno != ENOENT) warn_once("cache directory", strerror(errno));
        return -1;
    }
    struct stat st;
    if (fstat(rfd, &st) != 0 || !trusted(&st, 1)) {
        warn_once("cache directory is not owned by this user or is writable by others", g.root);
        close(rfd);
        return -1;
    }
    return rfd;
}

/* The partition directory for this build/host key and image, as an open fd
 * checked against the trust model; -1 if there is none (create == 0) or it
 * cannot be trusted. Caller holds an fd window. */
static int open_partition(int create) {
    char part[48];
    snprintf(part, sizeof part, "%016llx-%016llx", (unsigned long long)g.key,
             (unsigned long long)g.image);
    int rfd = open_root(create);
    if (rfd < 0) return -1;
    struct stat st;
    if (create) mkdirat(rfd, part, 0700);
    int dfd = openat(rfd, part, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    close(rfd);
    if (dfd < 0) return -1;
    if (fstat(dfd, &st) != 0 || !trusted(&st, 1)) {
        warn_once("partition directory fails the ownership check", part);
        close(dfd);
        return -1;
    }
    return dfd;
}

static int seg_map(int dfd, const char *name, PCSeg *out) {
    int fd = openat(dfd, name, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) return -1;
    struct stat st;
    void *m = MAP_FAILED;
    if (fstat(fd, &st) == 0 && trusted(&st, 0) && st.st_size >= (off_t)sizeof(PCHdr) &&
        (u64)st.st_size <= PC_FILE_MAX && !(st.st_size & 7))
        m = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    if (m == MAP_FAILED) {
        close(fd);
        return -1;
    }
    size_t size = (size_t)st.st_size;
    PCHdr h;
    memcpy(&h, m, sizeof h);
    u64 table_bytes = 4ull * h.table_size;
    int ok = !memcmp(h.magic, "A64PCSEG", 8) && h.version == PC_VERSION &&
             h.hdr_bytes == sizeof h && h.key == g.key && h.image == g.image &&
             h.total_size == size && h.table_size >= 2 && h.table_size <= (1u << 24) &&
             !(h.table_size & (h.table_size - 1)) &&
             sizeof h + table_bytes <= size;
    if (ok) {
        u64 c = pc_hash(&h, offsetof(PCHdr, csum), g.key) ^
                pc_hash((const u8 *)m + sizeof h, table_bytes, g.key);
        ok = c == h.csum;
    }
    if (ok && time(NULL) - st.st_mtime > PC_TOUCH_AFTER) futimens(fd, NULL);
    close(fd);
    if (!ok) {
        munmap(m, size);
        return -1;
    }
    out->base = m;
    out->size = size;
    out->table = (const u32 *)((const u8 *)m + sizeof h);
    out->table_size = h.table_size;
    snprintf(out->name, sizeof out->name, "%s", name);
    return 0;
}

static void drop_seen(void) {
    if (g.seen) munmap(g.seen, 8ull << PC_SEEN_BITS);
    g.seen = NULL;
    g.nseen = 0;
}

static void unload(void) {
    for (int i = 0; i < g.nsegs; i++) munmap((void *)g.segs[i].base, g.segs[i].size);
    g.nsegs = 0;
    g.seg_bytes = 0;
    if (g.rec) munmap(g.rec, PC_REC_CAP);
    g.rec = NULL;
    g.rec_len = 0;
    drop_seen();
}

static int name_is_seg(const char *n) {
    size_t l = strlen(n);
    return l == 20 && !strcmp(n + 16, ".seg");
}

/* Is `a` the same path as `b` or inside it, or the reverse? Both canonical. */
static int overlaps(const char *a, const char *b) {
    size_t la = strlen(a), lb = strlen(b), n = la < lb ? la : lb;
    if (!strcmp(a, "/") || !strcmp(b, "/")) return 1;
    if (strncmp(a, b, n)) return 0;
    return la == lb || (la < lb ? b[la] == '/' : a[lb] == '/');
}

/* The guest can write its rootfs and every read-write bind source, and a
 * writable cache is native code run in the emulator. With rootfs "/" there is
 * no containment to protect. */
static int guest_reachable(void) {
    if (!g.rootfs[0]) return 0;
    char dir[PATH_MAX], root[PATH_MAX], real[PATH_MAX];
    snprintf(dir, sizeof dir, "%s", g.root);
    size_t n = strlen(dir);
    while (n > 1 && dir[n - 1] == '/') dir[--n] = 0;
    char *slash = strrchr(dir, '/');
    if (!slash) return 0;
    const char *base = slash + 1;
    if (slash == dir) slash[1] = 0;
    else *slash = 0;
    if (!realpath(dir, real)) return 0;
    snprintf(root, sizeof root, "%s%s%s", real, strcmp(real, "/") ? "/" : "", base);
    if (overlaps(root, g.rootfs)) return 1;
    char guest[PATH_MAX], host[PATH_MAX];
    int ro;
    for (int i = 0, nb = bind_count(); i < nb; i++)
        if (bind_get(i, guest, host, &ro) && !ro && overlaps(root, host)) return 1;
    return 0;
}

static void load_all(void) {
    u64 t0 = g.stats ? sprof_now() : 0;
    int ok = 0;
    fdwin_enter();
    if (guest_reachable())
        warn_once("cache directory is reachable from the guest (inside the rootfs or a "
                  "writable bind)", g.root);
    else if (build_key() == 0) {
        int dfd = open_partition(1);
        if (dfd >= 0) {
            ok = 1;
            int lfd = dup(dfd);
            DIR *d = lfd >= 0 ? fdopendir(lfd) : NULL;
            if (d) {
                struct dirent *de;
                while ((de = readdir(d)) != NULL) {
                    if (!name_is_seg(de->d_name)) continue;
                    if (g.nsegs >= PC_MAX_SEGS) break;
                    if (seg_map(dfd, de->d_name, &g.segs[g.nsegs]) == 0) {
                        g.seg_bytes += g.segs[g.nsegs].size;
                        g.nsegs++;
                    } else {
                        g.segs_bad++;
                    }
                }
                closedir(d);
            } else if (lfd >= 0) {
                close(lfd);
            }
            close(dfd);
        }
    }
    fdwin_leave();
    if (g.stats) g.load_ns += sprof_now() - t0;
    __atomic_store_n(&g.st, ok ? ST_READY : ST_FAILED, __ATOMIC_RELEASE);
}

int pcache_active(void) {
    int st = __atomic_load_n(&g.st, __ATOMIC_ACQUIRE);
    if (st == ST_READY) return 1;
    if (st == ST_FAILED) return 0;
    if (g.env_state == ENV_UNPARSED) env_parse();
    if (g.env_state == ENV_OFF || !g.img_valid) return 0;
    int idle = ST_IDLE;
    if (st == ST_IDLE &&
        __atomic_compare_exchange_n(&g.st, &idle, ST_LOADING, 0, __ATOMIC_ACQ_REL,
                                    __ATOMIC_ACQUIRE))
        load_all();
    while (__atomic_load_n(&g.st, __ATOMIC_ACQUIRE) == ST_LOADING) usleep(50);
    return __atomic_load_n(&g.st, __ATOMIC_ACQUIRE) == ST_READY;
}

void pcache_image(const char *rootfs, const char *path, int fd, u64 exe_lo, u64 exe_hi,
                  u64 interp_lo, u64 interp_hi) {
    if (g.env_state == ENV_UNPARSED) env_parse();
    if (g.env_state != ENV_ON) return;
    snprintf(g.rootfs, sizeof g.rootfs, "%s", rootfs);
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) return;
    size_t n = strlen(path);
    g.image = pc_hash(path, n & ~7ull,
                      (u64)st.st_size ^ ((u64)st.st_mtim.tv_sec * K1) ^ (u64)st.st_mtim.tv_nsec);
    u64 tail = 0;
    memcpy(&tail, path + (n & ~7ull), n & 7);
    g.image = pc_hash(&tail, 8, g.image);
    g.lo[0] = exe_lo; g.hi[0] = exe_hi;
    g.lo[1] = interp_lo; g.hi[1] = interp_hi;
    g.img_valid = 1;
    __atomic_store_n(&g.st, ST_IDLE, __ATOMIC_RELEASE);
}

/* ---- lookup ---- */

static int lookup_one(CPU *c, u64 pc, u8 fpmode, PCHit *hit);

int pcache_lookup(CPU *c, u64 pc, u8 fpmode, PCHit *hit) {
    if (!g.stats) return lookup_one(c, pc, fpmode, hit);
    u64 t0 = sprof_now();
    int r = lookup_one(c, pc, fpmode, hit);
    stat_add(&g.lookup_ns, sprof_now() - t0);
    return r;
}

void pcache_time_install(u64 ns) { stat_add(&g.install_ns, ns); }

static int lookup_one(CPU *c, u64 pc, u8 fpmode, PCHit *hit) {
    u32 w0;
    if (!mem_ifetch(c, pc, &w0)) return -1;
    const u8 *page = g_fcache.host + (pc & 0xfff);
    u64 room = 4096 - (pc & 0xfff);
    int seen = 0;
    for (int s = 0; s < g.nsegs; s++) {
        const PCSeg *sg = &g.segs[s];
        u32 mask = sg->table_size - 1, h = pc_slot(pc) & mask;
        for (u32 n = 0; n < sg->table_size; n++, h = (h + 1) & mask) {
            u32 o = sg->table[h];
            if (!o) break;
            u64 off = 8ull * o;
            if (off < sizeof(PCHdr) + 4ull * sg->table_size ||
                off + sizeof(PCEnt) > sg->size) {
                stat_add(&g.corrupt, 1);
                break;
            }
            PCEnt eh;
            memcpy(&eh, sg->base + off, sizeof eh);
            if (eh.pc != pc || eh.fpmode != fpmode) continue;
            u64 size = ent_size(&eh);
            if (!size || off + size > sg->size) {
                stat_add(&g.corrupt, 1);
                continue;
            }
            u64 wbytes = 4ull * eh.ninsns;
            if (wbytes > room) continue;
            if (memcmp(sg->base + off + size - al8(wbytes), page, wbytes)) {
                seen = 1;
                continue;
            }
            memcpy(hit->buf, sg->base + off, size);
            const u8 *e = (const u8 *)hit->buf;
            memcpy(&eh, e, sizeof eh);
            if (ent_size(&eh) != size || ent_csum(e, size) != eh.csum ||
                !ent_sane(&eh, e) || memcmp(ent_words(&eh, e), page, wbytes)) {
                stat_add(&g.corrupt, 1);
                continue;
            }
            hit->reloc = ent_reloc(e);
            hit->fix = ent_fix(&eh, e);
            hit->code = ent_code(&eh, e);
            hit->exit_pc[0] = eh.exit_pc[0]; hit->exit_pc[1] = eh.exit_pc[1];
            hit->exit_off[0] = eh.exit_off[0]; hit->exit_off[1] = eh.exit_off[1];
            hit->ninsns = eh.ninsns; hit->code_len = eh.code_len;
            hit->nreloc = eh.nreloc; hit->nfix = eh.nfix;
            stat_add(&g.hits, 1);
            return 1;
        }
    }
    stat_add(seen ? &g.stale : &g.misses, 1);
    if (seen) stat_add(&g.misses, 1);
    return 0;
}

void pcache_materialize(const PCHit *h, u8 *rw, const u8 *rx,
                        const u8 *epilogue_rx, u32 block_index) {
    memcpy(rw, h->code, h->code_len);
    for (u32 i = 0; i < h->nreloc; i++) {
        u32 off = h->reloc[i] >> 2, kind = h->reloc[i] & 3;
        if (kind == JREL_EPI) {
            s32 rel = (s32)(epilogue_rx - (rx + off + 4));
            memcpy(rw + off, &rel, 4);
        } else {
            u32 eid = (block_index << 1) | (kind == JREL_EID1);
            memcpy(rw + off, &eid, 4);
        }
    }
}

int pcache_same(const PCHit *h, const JitEnv *env, const JBlock *b,
                u32 fixups_before, u32 code_len) {
    u32 base = (u32)(b->code - env->cache_rx);
    if (g.verify && (h->code_len != code_len || h->ninsns != b->ninsns ||
        h->exit_pc[0] != b->exit_pc[0] || h->exit_pc[1] != b->exit_pc[1] ||
        h->exit_off[0] != b->exit_off[0] || h->exit_off[1] != b->exit_off[1] ||
        h->nfix != env->nfixups - fixups_before))
        fprintf(stderr, "pcache verify: metadata differs: len %u/%u ninsns %u/%u exit_pc %llx,%llx/%llx,%llx exit_off %u,%u/%u,%u nfix %u/%u\n",
                h->code_len, code_len, h->ninsns, b->ninsns,
                (unsigned long long)h->exit_pc[0], (unsigned long long)h->exit_pc[1],
                (unsigned long long)b->exit_pc[0], (unsigned long long)b->exit_pc[1],
                h->exit_off[0], h->exit_off[1], b->exit_off[0], b->exit_off[1],
                h->nfix, env->nfixups - fixups_before);
    if (h->code_len != code_len || h->ninsns != b->ninsns ||
        h->exit_pc[0] != b->exit_pc[0] || h->exit_pc[1] != b->exit_pc[1] ||
        h->exit_off[0] != b->exit_off[0] || h->exit_off[1] != b->exit_off[1] ||
        h->nfix != env->nfixups - fixups_before)
        return 0;
    for (u32 i = 0; i < h->nfix; i++) {
        const JFixup *f = &env->fixups[fixups_before + i];
        if (f->fast - base != h->fix[2 * i] || f->slow - base != h->fix[2 * i + 1])
            return 0;
    }
    u8 *tmp = malloc(code_len);
    if (!tmp) return 0;
    pcache_materialize(h, tmp, b->code, env->epilogue_rx, (u32)(b - env->arena));
    const u8 *fresh = env->cache_rw + base;
    int same = !memcmp(tmp, fresh, code_len);
    if (!same) {
        u32 i = 0;
        while (tmp[i] == fresh[i]) i++;
        fprintf(stderr, "pcache verify: first difference at +%u of %u (cached %02x fresh %02x), nreloc=%u\n",
                i, code_len, tmp[i], fresh[i], h->nreloc);
    }
    free(tmp);
    return same;
}

static __thread PCHit *t_hit;

PCHit *pcache_hit_buf(void) {
    if (!t_hit) t_hit = malloc(sizeof *t_hit);
    return t_hit;
}

void pcache_hit_free(void) {
    free(t_hit);
    t_hit = NULL;
}

/* ---- recording ---- */

static void rec_lock(void) {
    while (__atomic_exchange_n(&g.rec_lock, 1, __ATOMIC_ACQUIRE)) usleep(10);
}
static void rec_unlock(void) { __atomic_store_n(&g.rec_lock, 0, __ATOMIC_RELEASE); }

void pcache_record(const JitEnv *env, const JBlock *b, u8 fpmode, const u32 *words,
                   u32 code_len, u32 fixups_before) {
    if (__atomic_load_n(&g.st, __ATOMIC_ACQUIRE) != ST_READY) return;
    u64 pc = b->pc;
    if (!((pc >= g.lo[0] && pc < g.hi[0]) || (pc >= g.lo[1] && pc < g.hi[1])) ||
        env->reloc->ovf || env->nfixups - fixups_before > PCACHE_FIX_MAX ||
        env->nfixups >= JIT_MAX_FIXUPS) {
        stat_add(&g.skipped, 1);
        return;
    }
    PCEnt eh = {0};
    eh.pc = pc;
    eh.exit_pc[0] = b->exit_pc[0]; eh.exit_pc[1] = b->exit_pc[1];
    eh.ninsns = b->ninsns; eh.code_len = code_len;
    eh.exit_off[0] = b->exit_off[0]; eh.exit_off[1] = b->exit_off[1];
    eh.nreloc = env->reloc->n; eh.nfix = env->nfixups - fixups_before;
    eh.fpmode = fpmode;
    u64 size = ent_size(&eh);
    u32 base = (u32)(b->code - env->cache_rx);
    if (!size) { stat_add(&g.skipped, 1); return; }
    u64 key = pc_hash(words, (4ull * eh.ninsns) & ~7ull, pc ^ ((u64)fpmode << 56));
    if (eh.ninsns & 1) key = (key ^ words[eh.ninsns - 1]) * K2;
    key |= 1;
    rec_lock();
    if (!g.seen)
        g.seen = mmap(NULL, 8ull << PC_SEEN_BITS, PROT_READ | PROT_WRITE,
                      MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (g.seen == MAP_FAILED) g.seen = NULL;
    if (g.seen && g.nseen < (3u << PC_SEEN_BITS) / 4) {
        u32 m = (1u << PC_SEEN_BITS) - 1, h = (u32)(key >> 32) & m;
        while (g.seen[h] && g.seen[h] != key) h = (h + 1) & m;
        if (g.seen[h] == key) {
            rec_unlock();
            return;
        }
        g.seen[h] = key;
        g.nseen++;
    }
    if (!g.rec) {
        void *m = mmap(NULL, PC_REC_CAP, PROT_READ | PROT_WRITE,
                       MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        if (m != MAP_FAILED) g.rec = m;
    }
    if (!g.rec || g.rec_len + size > PC_REC_CAP) {
        rec_unlock();
        stat_add(&g.skipped, 1);
        return;
    }
    u8 *e = g.rec + g.rec_len;
    u32 *rl = (u32 *)(e + sizeof eh), *fx = rl + eh.nreloc;
    memcpy(e, &eh, sizeof eh);
    memcpy(rl, env->reloc->v, 4ull * eh.nreloc);
    int ok = 1;
    for (u32 i = 0; i < eh.nfix; i++) {
        const JFixup *f = &env->fixups[fixups_before + i];
        if (f->fast < base || f->slow < base) ok = 0;
        fx[2 * i] = f->fast - base;
        fx[2 * i + 1] = f->slow - base;
    }
    u8 *code = e + sizeof eh + al8(4ull * (eh.nreloc + 2ull * eh.nfix));
    memcpy(code, env->cache_rw + base, code_len);
    memset(code + code_len, 0, al8(code_len) - code_len);
    u8 *w = code + al8(code_len);
    memcpy(w, words, 4ull * eh.ninsns);
    memset(w + 4ull * eh.ninsns, 0, al8(4ull * eh.ninsns) - 4ull * eh.ninsns);
    memset(rl + eh.nreloc + 2ull * eh.nfix, 0,
           al8(4ull * (eh.nreloc + 2ull * eh.nfix)) - 4ull * (eh.nreloc + 2ull * eh.nfix));
    if (ok) {
        eh.csum = ent_csum(e, size);
        memcpy(e, &eh, 8);
        g.rec_len += size;
        stat_add(&g.recorded, 1);
    } else {
        stat_add(&g.skipped, 1);
    }
    rec_unlock();
}

/* ---- writing ---- */

typedef struct { const u8 *p; u64 size; } Item;

static int item_same(const Item *a, const Item *b) {
    PCEnt x, y;
    memcpy(&x, a->p, sizeof x);
    memcpy(&y, b->p, sizeof y);
    return x.pc == y.pc && x.fpmode == y.fpmode && x.ninsns == y.ninsns &&
           !memcmp(a->p + a->size - al8(4ull * x.ninsns),
                   b->p + b->size - al8(4ull * y.ninsns), 4ull * x.ninsns);
}

typedef struct {
    long long mtime;
    u64 size;
    char part[34], name[24];
} Old;

static int old_cmp(const void *a, const void *b) {
    long long x = ((const Old *)a)->mtime, y = ((const Old *)b)->mtime;
    return (x > y) - (x < y);
}

static int name_is_part(const char *n) { return strlen(n) == 33 && n[16] == '-'; }

/* Keeps the root under g.root_max by unlinking the least recently used
 * segments (mtime, refreshed by loaders), never the one just written, and
 * sweeps stale temp files and emptied partitions. Races with other processes
 * only cost them a cache write or a re-translation. Caller holds an fd window. */
static void evict(const char *keep_part, const char *keep_seg) {
    int rfd = open_root(0);
    if (rfd < 0) return;
    int lfd = dup(rfd);
    DIR *rd = lfd >= 0 ? fdopendir(lfd) : NULL;
    if (!rd) {
        if (lfd >= 0) close(lfd);
        close(rfd);
        return;
    }
    size_t n = 0, cap = 256;
    Old *v = malloc(cap * sizeof *v);
    u64 total = 0;
    time_t now = time(NULL);
    struct dirent *pe;
    while (v && (pe = readdir(rd)) != NULL) {
        if (!name_is_part(pe->d_name)) continue;
        int pfd = openat(rfd, pe->d_name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (pfd < 0) continue;
        struct stat ps;
        int qfd = fstat(pfd, &ps) == 0 && trusted(&ps, 1) ? dup(pfd) : -1;
        DIR *pd = qfd >= 0 ? fdopendir(qfd) : NULL;
        if (!pd && qfd >= 0) close(qfd);
        struct dirent *de;
        while (pd && (de = readdir(pd)) != NULL) {
            int seg = name_is_seg(de->d_name), tmp = !strncmp(de->d_name, ".tmp.", 5);
            struct stat st;
            if ((!seg && !tmp) || fstatat(pfd, de->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0 ||
                !S_ISREG(st.st_mode) || st.st_uid != geteuid())
                continue;
            if (tmp) {
                if (now - st.st_mtime > PC_TMP_AGE) unlinkat(pfd, de->d_name, 0);
                continue;
            }
            total += (u64)st.st_size;
            if (n == PC_EVICT_MAX) continue;
            if (n == cap) {
                Old *t = realloc(v, 2 * cap * sizeof *v);
                if (!t) continue;
                v = t;
                cap *= 2;
            }
            v[n].mtime = st.st_mtim.tv_sec * 1000000000ll + st.st_mtim.tv_nsec;
            v[n].size = (u64)st.st_size;
            snprintf(v[n].part, sizeof v[n].part, "%s", pe->d_name);
            snprintf(v[n].name, sizeof v[n].name, "%s", de->d_name);
            n++;
        }
        if (pd) closedir(pd);
        close(pfd);
    }
    closedir(rd);
    if (v && total > g.root_max) {
        qsort(v, n, sizeof *v, old_cmp);
        for (size_t i = 0; i < n && total > g.root_max; i++) {
            if (!strcmp(v[i].part, keep_part) && !strcmp(v[i].name, keep_seg)) continue;
            char path[80];
            snprintf(path, sizeof path, "%s/%s", v[i].part, v[i].name);
            if (unlinkat(rfd, path, 0) == 0) {
                total -= v[i].size;
                stat_add(&g.evicted, v[i].size);
                unlinkat(rfd, v[i].part, AT_REMOVEDIR);
            }
        }
    }
    free(v);
    close(rfd);
}

static int write_all(int fd, const u8 *p, size_t n) {
    while (n) {
        ssize_t w = write(fd, p, n);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) return -1;
        p += w; n -= (size_t)w;
    }
    return 0;
}

static void write_segment(int merge, const u8 *rec, size_t rec_len) {
    size_t cap = 256, n = 0;
    Item *items = malloc(cap * sizeof *items);
    if (!items) return;
    int ok = 1;
#define ADD(ptr, sz) do { \
        if (n == cap) { cap *= 2; Item *t = realloc(items, cap * sizeof *items); \
                        if (!t) { ok = 0; break; } items = t; } \
        items[n].p = (ptr); items[n].size = (sz); n++; } while (0)
    if (merge) {
        for (int s = 0; s < g.nsegs && ok; s++) {
            const PCSeg *sg = &g.segs[s];
            for (u32 h = 0; h < sg->table_size && ok; h++) {
                u32 o = sg->table[h];
                if (!o) continue;
                u64 off = 8ull * o;
                PCEnt eh;
                if (off < sizeof(PCHdr) + 4ull * sg->table_size ||
                    off + sizeof eh > sg->size) continue;
                memcpy(&eh, sg->base + off, sizeof eh);
                u64 size = ent_size(&eh);
                if (size && off + size <= sg->size) ADD(sg->base + off, size);
            }
        }
    }
    for (size_t off = 0; ok && off < rec_len; ) {
        PCEnt eh;
        memcpy(&eh, rec + off, sizeof eh);
        u64 size = ent_size(&eh);
        if (!size || off + size > rec_len) break;
        ADD(rec + off, size);
        off += size;
    }
    u32 tsize = 16;
    while (tsize < 2 * n) tsize <<= 1;
    u64 total = sizeof(PCHdr) + 4ull * tsize;
    for (size_t i = 0; ok && i < n; i++) total += items[i].size;
    u8 *out = ok ? malloc(total) : NULL;
    if (!out) goto done;
    u32 *table = (u32 *)(out + sizeof(PCHdr));
    memset(table, 0, 4ull * tsize);
    u64 cur = sizeof(PCHdr) + 4ull * tsize, namesum = 0;
    u32 kept = 0;
    for (size_t i = 0; i < n; i++) {
        PCEnt eh;
        memcpy(&eh, items[i].p, sizeof eh);
        u32 h = pc_slot(eh.pc) & (tsize - 1);
        int dup = 0;
        while (table[h]) {
            const u8 *q = out + 8ull * table[h];
            PCEnt qh;
            memcpy(&qh, q, sizeof qh);
            Item qi = {q, ent_size(&qh)};
            if (qh.pc == eh.pc && item_same(&items[i], &qi)) { dup = 1; break; }
            h = (h + 1) & (tsize - 1);
        }
        if (dup) continue;
        memcpy(out + cur, items[i].p, items[i].size);
        const u8 *e = out + cur;
        memcpy(&eh, e, sizeof eh);
        if (ent_csum(e, items[i].size) != eh.csum || !ent_sane(&eh, e)) continue;
        table[h] = (u32)(cur / 8);
        cur += items[i].size;
        namesum = namesum * K1 + eh.csum;
        kept++;
    }
    if (!kept) goto done;
    PCHdr hd = {{'A','6','4','P','C','S','E','G'}, PC_VERSION, sizeof hd, g.key, g.image,
                kept, tsize, cur, 0};
    hd.csum = pc_hash(&hd, offsetof(PCHdr, csum), g.key) ^
              pc_hash(table, 4ull * tsize, g.key);
    memcpy(out, &hd, sizeof hd);
    char name[40], tmp[64];
    snprintf(name, sizeof name, "%016llx.seg",
             (unsigned long long)pc_hash(&(u64[2]){hd.csum, namesum}, 16, 7));
    snprintf(tmp, sizeof tmp, ".tmp.%d.%llx", (int)getpid(),
             (unsigned long long)(sprof_now() & 0xffffff));
    fdwin_enter();
    int dfd = open_partition(1), wrote = 0;
    if (dfd >= 0) {
        int fd = openat(dfd, tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
        if (fd >= 0) {
            int wr = write_all(fd, out, cur);
            if (close(fd) != 0) wr = -1;
            if (wr == 0 && renameat(dfd, tmp, dfd, name) == 0) {
                stat_add(&g.wrote_bytes, cur);
                stat_add(&g.wrote_ents, kept);
                wrote = 1;
                if (merge)
                    for (int s = 0; s < g.nsegs; s++)
                        if (strcmp(g.segs[s].name, name)) unlinkat(dfd, g.segs[s].name, 0);
            } else {
                unlinkat(dfd, tmp, 0);
            }
        }
        close(dfd);
        if (wrote) {
            char part[48];
            snprintf(part, sizeof part, "%016llx-%016llx", (unsigned long long)g.key,
                     (unsigned long long)g.image);
            evict(part, name);
        }
    }
    fdwin_leave();
done:
    free(out);
    free(items);
#undef ADD
}

void pcache_flush(void) {
    if (__atomic_load_n(&g.st, __ATOMIC_ACQUIRE) != ST_READY) return;
    /* Take the buffer and let other threads go on recording into a fresh one
     * (dropped at exit): the spin lock never spans the merge's allocation and I/O. */
    rec_lock();
    u8 *rec = g.rec;
    size_t rec_len = g.rec_len;
    g.rec = NULL;
    g.rec_len = 0;
    rec_unlock();
    u64 t0 = g.stats ? sprof_now() : 0;
    int crowded = g.nsegs >= PC_MERGE_AT;
    if ((rec_len || crowded) && g.seg_bytes < PC_PART_MAX)
        write_segment(g.nsegs + 1 > PC_MERGE_AT, rec, rec_len);
    else if (rec_len) stat_add(&g.skipped, 1);
    if (rec) munmap(rec, PC_REC_CAP);
    if (g.stats) {
        g.write_ns += sprof_now() - t0;
        fprintf(stderr,
                "[a64pcache] pid=%d segs=%d seg_bytes=%llu hits=%llu misses=%llu stale=%llu "
                "corrupt=%llu segs_bad=%llu recorded=%llu skipped=%llu wrote_ents=%llu "
                "wrote_bytes=%llu evicted=%llu load_ms=%.3f write_ms=%.3f lookup_ms=%.3f install_ms=%.3f\n",
                (int)getpid(), g.nsegs, (unsigned long long)g.seg_bytes,
                (unsigned long long)g.hits, (unsigned long long)g.misses,
                (unsigned long long)g.stale, (unsigned long long)g.corrupt,
                (unsigned long long)g.segs_bad, (unsigned long long)g.recorded,
                (unsigned long long)g.skipped, (unsigned long long)g.wrote_ents,
                (unsigned long long)g.wrote_bytes, (unsigned long long)g.evicted,
                (double)g.load_ns / 1e6,
                (double)g.write_ns / 1e6, (double)g.lookup_ns / 1e6,
                (double)g.install_ns / 1e6);
        g.hits = g.misses = g.stale = g.corrupt = g.recorded = g.skipped = 0;
        g.wrote_bytes = g.wrote_ents = g.load_ns = g.write_ns = g.segs_bad = 0;
        g.evicted = 0;
        g.lookup_ns = g.install_ns = 0;
    }
}

void pcache_exec(void) {
    if (g.env_state != ENV_ON) return;
    pcache_flush();
    unload();
    g.img_valid = 0;
    __atomic_store_n(&g.st, ST_IDLE, __ATOMIC_RELEASE);
}

void pcache_fork_child(void) {
    if (g.env_state != ENV_ON) return;
    g.rec_lock = 0;
    g.rec_len = 0;
    drop_seen();
    g.hits = g.misses = g.stale = g.corrupt = g.recorded = g.skipped = 0;
    g.wrote_bytes = g.wrote_ents = g.load_ns = g.write_ns = g.segs_bad = 0;
    g.evicted = 0;
}

#endif /* __x86_64__ */
