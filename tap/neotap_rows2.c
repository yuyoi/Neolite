/* neotap_rows2: neotap.c plus the two parts that the experimental two-rows mode of the llama.cpp patch needs. EXPERIMENTAL.
 *   NEOTAP_SHADOW=1: RADV's command buffers move to ordinary memory; the used ranges are pushed to the card at submit.
 *   neotap_nosync(1): submits leave imported buffers out of the kernel's buffer list, so a card does not wait for another.
 * Everything else is neotap.c.
 * Hooks libc ioctl() and mmap()/mmap64():
 *   GEM_CREATE -> handle size, GEM_MMAP + mmap -> handle CPU pointer, GEM_VA -> VA ranges,
 *   CS -> one metadata record per submit (always) and the full IB dwords (following
 *   INDIRECT_BUFFER chains) while the arm file exists.
 *
 * Env: NEOTAP_OUT=/path/tap.bin (required), NEOTAP_ARM=/path/armfile (IB dumps only while it exists;
 *      unset = never dump IBs, metadata only).
 * Build: gcc -O2 -msse4.1 -shared -fPIC -o libneotap_rows2.so neotap_rows2.c -I/usr/include/libdrm -ldl -lpthread
 *
 * Record format (little endian, u32 words): 'NTAP' kind len_words payload...
 *   kind 1 FDMP: fd, pci_bus
 *   kind 2 SUBM: fd, seq_lo, seq_hi(=0), t_ns_lo, t_ns_hi, ctx_id, nchunks, flags_dumped, then per IB chunk: ip_type, ring, va_lo, va_hi, ib_dw
 *   kind 3 IBDW: fd, submit_seq, va_lo, va_hi, ndw, dwords...
 *   kind 4 CHNK: fd, submit_seq, chunk_id, length_dw, dwords (non-IB chunks: BO lists, fences, syncobjs)
 */
#define _GNU_SOURCE
#include <fcntl.h>
#include <unistd.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <smmintrin.h>
#include <drm.h>
#include <amdgpu_drm.h>

typedef struct { int fd; uint32_t handle; uint64_t size, mmap_off; void *cpu; void *real; uint64_t maplen; int noshadow; } bo_t;   /* real = our own mapping of a shadowed BO */
typedef struct { int fd; uint32_t handle; uint64_t va, off, size; uint32_t flags; } map_t;
static bo_t *bos; static size_t nbos, cbos;
static map_t *maps; static size_t nmaps, cmaps;
static int fdbus[4096];
static uint64_t fdkey_c[4096];
static uint64_t st_creates, st_mmaps, st_vas, st_miss;
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static FILE *out; static const char *arm; static uint64_t nsub;
static int (*real_ioctl)(int, unsigned long, ...);
/* no-wait submits */
typedef struct { int key; uint32_t handle; } imp_t;
static imp_t imps[64]; static int nimps;
static volatile int nosync_on;
static uint64_t st_ns_sub, st_ns_drop, st_ns_nolist, st_ns_same, st_ns_calls;
static __thread struct drm_amdgpu_bo_list_entry *ns_buf; static __thread uint32_t ns_cap;
__attribute__((visibility("default"))) void neotap_nosync(int on) { nosync_on = on; if (on) __sync_fetch_and_add(&st_ns_calls, 1); }
static void *(*real_mmap)(void *, size_t, int, int, int, off_t);
static void *(*real_mmap64)(void *, size_t, int, int, int, off64_t);

/* ---- Neolite replay state: armed submits, flattened at capture time (RADV recycles its IBs) ---- */
typedef struct { uint32_t ip, ring, flags, ndw; uint32_t *dw; } cib_t;
typedef struct { int fd, key; uint64_t seq, t_ns; uint32_t nib; cib_t ib[4]; uint32_t nbo; struct drm_amdgpu_bo_list_entry *bo; uint32_t list_handle; } cap_t;
static cap_t *caps; static size_t ncaps, ccaps;
static __thread int in_play;
static const char *play;
static void *play_thread(void *);

static void init_once(void) {
    if (real_ioctl) return;
    real_ioctl = dlsym(RTLD_NEXT, "ioctl");
    real_mmap = dlsym(RTLD_NEXT, "mmap");
    real_mmap64 = dlsym(RTLD_NEXT, "mmap64");
    const char *p = getenv("NEOTAP_OUT");
    if (p) { char b[PATH_MAX]; snprintf(b, sizeof b, "%s.%d", p, (int)getpid()); out = fopen(b, "wb"); }
    arm = getenv("NEOTAP_ARM");
    play = getenv("NEOTAP_PLAY");
    if (play && out) { pthread_t th; pthread_create(&th, NULL, play_thread, NULL); pthread_detach(th); }
}
static void rec(uint32_t kind, const uint32_t *hdr, uint32_t nh, const uint32_t *data, uint32_t nd) {
    if (!out) return;
    uint32_t h[3] = {0x5041544E, kind, nh + nd};
    fwrite(h, 4, 3, out); fwrite(hdr, 4, nh, out); if (nd) fwrite(data, 4, nd, out);
}
static int K(int fd) {   /* canonical key per render node: rdev (dup'd fds share one GEM namespace) */
    if (fd < 0 || fd >= 4096) return fd;
    if (!fdkey_c[fd]) { struct stat st; fdkey_c[fd] = (fstat(fd, &st) == 0 && S_ISCHR(st.st_mode)) ? (0x100000000ull | (uint32_t)st.st_rdev) : (0x100000000ull | (uint32_t)(1000000 + fd)); }
    return (int)(uint32_t)fdkey_c[fd];
}
static bo_t *bo_find(int fd, uint32_t h) { for (size_t i = nbos; i-- > 0;) if (bos[i].fd == fd && bos[i].handle == h) return &bos[i]; return NULL; }
static bo_t *bo_get(int fd, uint32_t h) {
    bo_t *b = bo_find(fd, h); if (b) return b;
    if (nbos == cbos) { cbos = cbos ? cbos * 2 : 256; bos = realloc(bos, cbos * sizeof *bos); }
    b = &bos[nbos++]; memset(b, 0, sizeof *b); b->fd = fd; b->handle = h; return b;
}
static void note_fd(int fd) {
    if (fd < 0 || fd >= 4096 || fdbus[fd]) return;
    char p[64], l[PATH_MAX], s[PATH_MAX], r[PATH_MAX];
    snprintf(p, sizeof p, "/proc/self/fd/%d", fd);
    ssize_t n = readlink(p, l, sizeof l - 1); if (n <= 0) return; l[n] = 0;
    const char *bn = strrchr(l, '/'); if (!bn) return;
    snprintf(s, sizeof s, "/sys/class/drm/%s/device", bn + 1);
    if (!realpath(s, r)) return;
    unsigned dom, bus, d, f; const char *rb = strrchr(r, '/');
    if (!rb || sscanf(rb + 1, "%x:%x:%x.%x", &dom, &bus, &d, &f) != 4) return;
    fdbus[fd] = 0x100 | bus;
    uint32_t hdr[2] = {(uint32_t)fd, bus}; rec(1, hdr, 2, 0, 0);
}
/* CPU pointer for a GPU VA on this fd, and how many bytes are valid from there */
static void rec(uint32_t kind, const uint32_t *hdr, uint32_t nh, const uint32_t *data, uint32_t nd);
static int cur_fd = -1;   /* RADV fd of the submit being captured: used to map BOs RADV mapped some other way */
static bo_t *vc_bo; static uint64_t vc_off; static uint32_t vc_flags;   /* BO, offset and GPU-side flags of the last va_cpu() hit */
static const uint32_t *va_cpu(int fd, uint64_t va, uint64_t *avail) {
    vc_bo = NULL; vc_off = 0; vc_flags = 0;
    for (size_t i = nmaps; i-- > 0;) {
        map_t *m = &maps[i];
        if (m->fd != fd || va < m->va || va >= m->va + m->size) continue;
        bo_t *b = bo_find(fd, m->handle);
        if (b && !b->cpu && cur_fd >= 0) {   /* map it ourselves, read-only */
            union drm_amdgpu_gem_mmap a; memset(&a, 0, sizeof a); a.in.handle = m->handle;
            if (real_ioctl(cur_fd, DRM_IOCTL_AMDGPU_GEM_MMAP, &a) == 0) {
                uint64_t len = b->size > m->off + m->size ? b->size : m->off + m->size;
                void *q = real_mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_SHARED, cur_fd, a.out.addr_ptr);
                if (q != MAP_FAILED) { b->cpu = q; st_mmaps++; }
            }
        }
        if (!b || !b->cpu) { uint32_t d[8] = {(uint32_t)fd, (uint32_t)va, (uint32_t)(va >> 32), 1, m->handle, b != NULL, 0, b ? (uint32_t)b->size : 0}; rec(5, d, 8, 0, 0); return NULL; }
        uint64_t o = m->off + (va - m->va); *avail = m->size - (va - m->va);
        vc_bo = b; vc_off = o; vc_flags = m->flags;
        return (const uint32_t *)((const char *)b->cpu + o);
    }
    { uint32_t d[8] = {(uint32_t)fd, (uint32_t)va, (uint32_t)(va >> 32), 0, 0, 0, 0, 0}; rec(5, d, 8, 0, 0); }
    return NULL;
}
static void dump_ib(int fd, uint64_t seq, uint64_t va, uint32_t ndw, int depth) {
    uint64_t avail = 0; const uint32_t *p = va_cpu(K(fd), va, &avail); if (!p) st_miss++;
    uint32_t hdr[5] = {(uint32_t)fd, (uint32_t)seq, (uint32_t)va, (uint32_t)(va >> 32), p ? ndw : 0};
    if (p && (uint64_t)ndw * 4 > avail) hdr[4] = ndw = (uint32_t)(avail / 4);
    rec(3, hdr, 5, p, p ? ndw : 0);
    if (!p || depth > 64) return;
    for (uint32_t i = 0; i < ndw;) {   /* follow INDIRECT_BUFFER (0x3F) / INDIRECT_BUFFER_CONST (0x33) */
        uint32_t h = p[i], t = h >> 30;
        if (t == 3) {
            uint32_t cnt = (h >> 16) & 0x3fff, op = (h >> 8) & 0xff;
            if ((op == 0x3F || op == 0x33) && i + 3 < ndw) {
                uint64_t a = p[i + 1] | ((uint64_t)(p[i + 2] & 0xffff) << 32);
                dump_ib(fd, seq, a, p[i + 3] & 0xfffff, depth + 1);
            }
            i += cnt + 2;
        } else if (t == 2) i += 1;
        else if (t == 0) i += ((h >> 16) & 0x3fff) + 2;
        else i += 1;
    }
}
static int nopf_on = -1, nopf_old = -1; static uint64_t st_nopf, st_nopf_keep, st_scan_dw, st_scan_ns;
/* Neolite live patch: turn RADV's CP-DMA shader prefetches (DMA_DATA, DST_SEL=nowhere) into same-size NOPs */
static void nopf_ib(int key, uint64_t va, uint32_t ndw, int depth) {
    uint64_t avail = 0; uint32_t *p = (uint32_t *)va_cpu(key, va, &avail);
    if (!p || depth > 64) return;
    if ((uint64_t)ndw * 4 > avail) ndw = (uint32_t)(avail / 4);
    st_scan_dw += ndw;
    for (uint32_t i = 0; i < ndw;) {
        uint32_t h = p[i], t = h >> 30, len = 1;
        if (t == 3) {
            uint32_t cnt = (h >> 16) & 0x3fff, op = (h >> 8) & 0xff; len = cnt + 2;
            if ((op == 0x3F || op == 0x33) && i + 3 < ndw) nopf_ib(key, p[i + 1] | ((uint64_t)(p[i + 2] & 0xffff) << 32), p[i + 3] & 0xfffff, depth + 1);
            /* GFX8: a prefetch is a self-copy into L2 (DST_SEL 3 = TC_L2, src == dst); a real CP-DMA copy has the
               same DST_SEL with src != dst and must stay */
            else if (op == 0x50 && len >= 7 && i + len <= ndw && ((p[i + 1] >> 20) & 3) == 3) {
                if (p[i + 2] == p[i + 4] && (p[i + 3] & 0xffff) == (p[i + 5] & 0xffff)) { p[i] = (h & ~(0xffu << 8)) | (0x10u << 8); st_nopf++; }
                else st_nopf_keep++;
            }
        } else if (t == 0) len = ((h >> 16) & 0x3fff) + 2;
        i += len;
    }
}
/* fast scan. RADV keeps its IBs in write-combined memory, where every plain load is a separate uncached bus
   read (the old scan paid one per packet header: ~15% of the submit thread on a 35B MoE model). Copy the IB out with streaming
   loads (one read per 64-byte line), walk the copy, and write the patches to the real IB. Same packets patched as
   nopf_ib(); chained IBs are taken from a list instead of recursion. NEOTAP_NOPF_OLD=1 selects the old scan. */
static uint32_t *sbuf; static size_t sbuf_dw;
__attribute__((target("sse4.1"))) static void wc_copy(uint32_t *dst, const uint32_t *src, uint32_t ndw) {
    uint32_t i = 0;
    while (i < ndw && ((uintptr_t)(src + i) & 15)) { dst[i] = src[i]; i++; }
    for (; i + 4 <= ndw; i += 4) _mm_storeu_si128((__m128i *)(dst + i), _mm_stream_load_si128((__m128i *)(uintptr_t)(src + i)));
    for (; i < ndw; i++) dst[i] = src[i];
}
/* ---- shadow IBs ---- */
static uint64_t st_why[10];   /* why a buffer was left alone */
static int shadow_on = -1; static uint64_t st_shadow, st_shadow_no, st_push_dw, st_vfail, st_vok, st_todo_over;
static void wc_push(uint32_t *dst, const uint32_t *src, uint32_t ndw) {
    uint32_t i = 0;
    while (i < ndw && ((uintptr_t)(dst + i) & 15)) { _mm_stream_si32((int *)(dst + i), (int)src[i]); i++; }
    for (; i + 4 <= ndw; i += 4) _mm_stream_si128((__m128i *)(dst + i), _mm_loadu_si128((const __m128i *)(src + i)));
    for (; i < ndw; i++) _mm_stream_si32((int *)(dst + i), (int)src[i]);
    _mm_sfence();
}
/* Replace the mapping RADV writes through with ordinary memory that holds the same bytes. Called with mu held, from the
   submit of a command buffer that lives in this BO, so nobody is writing to it. On any failure the BO stays as it is. */
static uint64_t st_lk_found, st_lk_many, st_lk_none;
/* RADV's own mapping of a BO, looked up in /proc/self/maps: a shared mapping of this card's device file at the BO's
   mmap offset that is not ours. Returns how many there are (the last one in *addr, *len). Called with mu held. */
static int find_radv_map(int fd, uint64_t off, const void *mine, void **addr, uint64_t *len) {
    char lnk[64], want[160]; snprintf(lnk, sizeof lnk, "/proc/self/fd/%d", fd);
    ssize_t k = readlink(lnk, want, sizeof want - 1); if (k <= 0) return -1; want[k] = 0;
    int mf = open("/proc/self/maps", O_RDONLY | O_CLOEXEC); if (mf < 0) return -1;
    static char buf[1 << 16]; size_t have = 0; int n = 0; ssize_t r;
    while ((r = read(mf, buf + have, sizeof buf - 1 - have)) > 0) {
        have += (size_t)r;
        char *line = buf, *nl;
        while ((nl = memchr(line, '\n', (size_t)(buf + have - line))) != NULL) {
            *nl = 0;
            unsigned long long s = 0, e = 0, o = 0; char perms[8] = {0};
            if (sscanf(line, "%llx-%llx %7s %llx", &s, &e, perms, &o) == 4 && o == off && perms[3] == 's' && (const void *)(uintptr_t)s != mine) {
                const char *pth = strchr(line, '/');
                if (pth && !strcmp(pth, want)) { *addr = (void *)(uintptr_t)s; *len = e - s; n++; }
            }
            line = nl + 1;
        }
        have = (size_t)(buf + have - line); memmove(buf, line, have);
        if (have >= sizeof buf - 1) have = 0;   /* a line longer than the buffer: drop it */
    }
    close(mf); return n;
}
/* Replace the mapping RADV writes through with ordinary memory that holds the same bytes. Called with mu held, from the
   submit of a command buffer that lives in this BO, so nobody is writing to it. On any failure the BO stays as it is. */
static void shadow_make(bo_t *b) {
    if (!b->cpu) { b->noshadow = 1; st_shadow_no++; st_why[0]++; return; }
    if (cur_fd < 0) { b->noshadow = 1; st_shadow_no++; st_why[2]++; return; }
    union drm_amdgpu_gem_mmap a; memset(&a, 0, sizeof a); a.in.handle = b->handle;
    if (real_ioctl(cur_fd, DRM_IOCTL_AMDGPU_GEM_MMAP, &a) != 0) { b->noshadow = 1; st_shadow_no++; st_why[3]++; return; }
    void *radv = b->cpu; uint64_t rlen = b->maplen;
    if (b->maplen) {   /* the mmap hook saw RADV map it: b->cpu is RADV's mapping */
        if (a.out.addr_ptr != b->mmap_off) { b->noshadow = 1; st_shadow_no++; st_why[4]++; return; }   /* not the BO RADV mapped */
    } else {           /* b->cpu is a mapping of our own (va_cpu made it): look RADV's up */
        int n = find_radv_map(cur_fd, a.out.addr_ptr, b->cpu, &radv, &rlen);
        if (n != 1) { b->noshadow = 1; st_shadow_no++; st_why[1]++; if (n > 1) st_lk_many++; else st_lk_none++; return; }
        st_lk_found++;
    }
    uint64_t len = (rlen + 4095) & ~(uint64_t)4095;
    if (!len || ((uintptr_t)radv & 4095)) { b->noshadow = 1; st_shadow_no++; st_why[2]++; return; }
    void *real = real_mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_SHARED, cur_fd, a.out.addr_ptr);
    if (real == MAP_FAILED) { b->noshadow = 1; st_shadow_no++; st_why[5]++; return; }
    void *tmp = real_mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (tmp == MAP_FAILED) { munmap(real, len); b->noshadow = 1; st_shadow_no++; st_why[6]++; return; }
    wc_copy((uint32_t *)tmp, (const uint32_t *)real, (uint32_t)(len / 4));   /* the one read of this BO from the card */
    {   /* our mapping and RADV's must show the same bytes (nobody writes this BO during its submit) */
        uint32_t chk[1024]; uint32_t n = len / 4 < 1024 ? (uint32_t)(len / 4) : 1024;
        wc_copy(chk, (const uint32_t *)radv, n);
        if (memcmp(chk, tmp, (size_t)n * 4)) { munmap(tmp, len); munmap(real, len); b->noshadow = 1; st_shadow_no++; st_why[7]++; return; }
    }
    /* move the copy over RADV's mapping: one step, the address is never unmapped */
    if (mremap(tmp, len, len, MREMAP_MAYMOVE | MREMAP_FIXED, radv) == MAP_FAILED) { munmap(tmp, len); munmap(real, len); b->noshadow = 1; st_shadow_no++; st_why[8]++; return; }
    b->cpu = radv; b->maplen = rlen; b->real = real; st_shadow++;
}
static void nopf_fast(int key, uint64_t va0, uint32_t ndw0) {
    struct { uint64_t va; uint32_t ndw; } todo[1024]; int nt = 0, done = 0;
    todo[nt].va = va0; todo[nt].ndw = ndw0; nt++;
    while (done < nt) {
        uint64_t va = todo[done].va; uint32_t ndw = todo[done].ndw; done++;
        uint64_t avail = 0; uint32_t *p = (uint32_t *)va_cpu(key, va, &avail);
        if (!p) continue;
        if ((uint64_t)ndw * 4 > avail) ndw = (uint32_t)(avail / 4);
        if (!ndw) continue;
        bo_t *sb = NULL; uint64_t soff = vc_off;
        if (shadow_on > 0 && vc_bo) {
            if (!vc_bo->real && !vc_bo->noshadow) {
                if (vc_flags & AMDGPU_VM_PAGE_WRITEABLE) { vc_bo->noshadow = 1; st_shadow_no++; st_why[9]++; }   /* the GPU may write it: not an IB buffer */
                else shadow_make(vc_bo);
            }
            if (vc_bo->real) {
                uint64_t blen = (vc_bo->maplen + 4095) & ~(uint64_t)4095;
                if (soff >= blen) continue;
                if (soff + (uint64_t)ndw * 4 > blen) ndw = (uint32_t)((blen - soff) / 4);
                sb = vc_bo;
            }
        }
        if ((!sb || shadow_on > 1) && ndw > sbuf_dw) {
            free(sbuf); sbuf = NULL; sbuf_dw = 0;
            size_t want = ((size_t)ndw + 16383) & ~(size_t)16383;
            void *m = NULL; if (posix_memalign(&m, 64, want * 4)) return;
            sbuf = m; sbuf_dw = want;
        }
        const uint32_t *q;
        if (sb) q = p;                                  /* ordinary memory: walk it in place */
        else { wc_copy(sbuf, p, ndw); q = sbuf; }
        st_scan_dw += ndw;
        for (uint32_t i = 0; i < ndw;) {
            uint32_t h = q[i], t = h >> 30, len = 1;
            if (t == 3) {
                uint32_t cnt = (h >> 16) & 0x3fff, op = (h >> 8) & 0xff; len = cnt + 2;
                if ((op == 0x3F || op == 0x33) && i + 3 < ndw) {
                    if (nt >= 1024) st_todo_over++;
                    if (nt < 1024) { todo[nt].va = q[i + 1] | ((uint64_t)(q[i + 2] & 0xffff) << 32); todo[nt].ndw = q[i + 3] & 0xfffff; nt++; }
                } else if (op == 0x50 && len >= 7 && i + len <= ndw && ((q[i + 1] >> 20) & 3) == 3) {
                    if (q[i + 2] == q[i + 4] && (q[i + 3] & 0xffff) == (q[i + 5] & 0xffff)) { p[i] = (h & ~(0xffu << 8)) | (0x10u << 8); st_nopf++; }
                    else st_nopf_keep++;
                }
            } else if (t == 0) len = ((h >> 16) & 0x3fff) + 2;
            i += len;
        }
        if (sb) {   /* push this IB range (patches included) to the card */
            uint32_t *r = (uint32_t *)((char *)sb->real + soff);
            wc_push(r, p, ndw); st_push_dw += ndw;
            if (shadow_on > 1 && sbuf && ndw <= sbuf_dw) { wc_copy(sbuf, r, ndw); if (memcmp(sbuf, p, (size_t)ndw * 4)) st_vfail++; else st_vok++; }
        }
    }
}
static int armed(void) { struct stat st; return arm && stat(arm, &st) == 0; }
static uint64_t now_ns(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000000000ull + t.tv_nsec; }

#define NR(r) (_IOC_TYPE(r) == DRM_IOCTL_BASE ? (int)_IOC_NR(r) : -1)   /* Mesa and libdrm encode some ioctls with different direction bits */
#define IS(r, x) (NR(r) == DRM_COMMAND_BASE + (x))
/* inline every INDIRECT_BUFFER: the replay gets one self-contained copy of what the CP would execute */
static void flat(int key, uint64_t va, uint32_t ndw, int depth, uint32_t **o, uint32_t *n, uint32_t *c) {
    uint64_t avail = 0; const uint32_t *p = va_cpu(key, va, &avail);
    if (!p || depth > 64) { st_miss++; return; }
    if ((uint64_t)ndw * 4 > avail) ndw = (uint32_t)(avail / 4);
    for (uint32_t i = 0; i < ndw;) {
        uint32_t h = p[i], t = h >> 30, len = 1;
        if (t == 3) {
            uint32_t cnt = (h >> 16) & 0x3fff, op = (h >> 8) & 0xff; len = cnt + 2;
            if ((op == 0x3F || op == 0x33) && i + 3 < ndw) {
                flat(key, p[i + 1] | ((uint64_t)(p[i + 2] & 0xffff) << 32), p[i + 3] & 0xfffff, depth + 1, o, n, c);
                i += len; continue;
            }
        } else if (t == 0) len = ((h >> 16) & 0x3fff) + 2;
        if (i + len > ndw) len = ndw - i;
        while (*n + len > *c) { *c = *c ? *c * 2 : 4096; *o = realloc(*o, *c * 4); }
        memcpy(*o + *n, p + i, len * 4); *n += len; i += len;
    }
}
static void capture(int fd, uint64_t seq, uint64_t t, const union drm_amdgpu_cs *cs) {
    if (ncaps == ccaps) { ccaps = ccaps ? ccaps * 2 : 256; caps = realloc(caps, ccaps * sizeof *caps); }
    cap_t *c = &caps[ncaps++]; memset(c, 0, sizeof *c);
    c->fd = fd; c->key = K(fd); c->seq = seq; c->t_ns = t; c->list_handle = cs->in.bo_list_handle;
    const uint64_t *cp = (const uint64_t *)(uintptr_t)cs->in.chunks;
    for (uint32_t k = 0; k < cs->in.num_chunks; k++) {
        const struct drm_amdgpu_cs_chunk *ch = (const void *)(uintptr_t)cp[k];
        if (ch->chunk_id == AMDGPU_CHUNK_ID_IB && c->nib < 4) {
            const struct drm_amdgpu_cs_chunk_ib *ib = (const void *)(uintptr_t)ch->chunk_data;
            cib_t *x = &c->ib[c->nib++]; uint32_t cap = 0;
            x->ip = ib->ip_type; x->ring = ib->ring; x->flags = ib->flags;
            flat(c->key, ib->va_start, ib->ib_bytes / 4, 0, &x->dw, &x->ndw, &cap);
        } else if (ch->chunk_id == AMDGPU_CHUNK_ID_BO_HANDLES) {
            const struct drm_amdgpu_bo_list_in *bl = (const void *)(uintptr_t)ch->chunk_data;
            c->nbo = bl->bo_number;
            c->bo = malloc(c->nbo * sizeof *c->bo);
            for (uint32_t i = 0; i < c->nbo; i++)
                memcpy(&c->bo[i], (const char *)(uintptr_t)bl->bo_info_ptr + (size_t)i * bl->bo_info_size, sizeof *c->bo);
        }
    }
}

int ioctl(int fd, unsigned long req, ...) {
    va_list ap; va_start(ap, req); void *arg = va_arg(ap, void *); va_end(ap);
    init_once();
    if (in_play) return real_ioctl(fd, req, arg);
    if (IS(req, DRM_AMDGPU_CS) && out) {
        pthread_mutex_lock(&mu);
        note_fd(fd);
        union drm_amdgpu_cs *cs = arg;
        uint64_t seq = nsub++;
        int dump = armed();
        uint32_t hdr[64]; uint32_t nh = 8;
        uint64_t t = now_ns();
        hdr[0] = fd; hdr[1] = (uint32_t)seq; hdr[2] = 0; hdr[3] = (uint32_t)t; hdr[4] = (uint32_t)(t >> 32);
        hdr[5] = cs->in.ctx_id; hdr[6] = cs->in.num_chunks; hdr[7] = dump;
        const uint64_t *cp = (const uint64_t *)(uintptr_t)cs->in.chunks;
        for (uint32_t c = 0; c < cs->in.num_chunks; c++) {
            const struct drm_amdgpu_cs_chunk *ch = (const void *)(uintptr_t)cp[c];
            if (ch->chunk_id == AMDGPU_CHUNK_ID_IB && nh + 5 <= 64) {
                const struct drm_amdgpu_cs_chunk_ib *ib = (const void *)(uintptr_t)ch->chunk_data;
                hdr[nh++] = ib->ip_type; hdr[nh++] = ib->ring;
                hdr[nh++] = (uint32_t)ib->va_start; hdr[nh++] = (uint32_t)(ib->va_start >> 32); hdr[nh++] = ib->ib_bytes / 4;
            }
        }
        rec(2, hdr, nh, 0, 0);
        cur_fd = fd;
        if (nopf_on < 0) nopf_on = getenv("NEOTAP_NOPF") != NULL;
        if (shadow_on < 0) { const char *sh = getenv("NEOTAP_SHADOW"); shadow_on = sh ? atoi(sh) : 0; }
        if (nopf_on) {
            if (nopf_old < 0) nopf_old = getenv("NEOTAP_NOPF_OLD") != NULL;
            uint64_t s0 = now_ns();
            const uint64_t *cq = (const uint64_t *)(uintptr_t)cs->in.chunks;
            for (uint32_t c = 0; c < cs->in.num_chunks; c++) {
                const struct drm_amdgpu_cs_chunk *ch = (const void *)(uintptr_t)cq[c];
                if (ch->chunk_id != AMDGPU_CHUNK_ID_IB) continue;
                const struct drm_amdgpu_cs_chunk_ib *ib = (const void *)(uintptr_t)ch->chunk_data;
                if (ib->ip_type == AMDGPU_HW_IP_COMPUTE) { if (nopf_old) nopf_ib(K(fd), ib->va_start, ib->ib_bytes / 4, 0); else nopf_fast(K(fd), ib->va_start, ib->ib_bytes / 4); }
            }
            st_scan_ns += now_ns() - s0;
        }
        if (dump && play) capture(fd, seq, t, cs);
        if (dump) {
            for (uint32_t c = 0; c < cs->in.num_chunks; c++) {
                const struct drm_amdgpu_cs_chunk *ch = (const void *)(uintptr_t)cp[c];
                if (ch->chunk_id == AMDGPU_CHUNK_ID_IB) {
                    const struct drm_amdgpu_cs_chunk_ib *ib = (const void *)(uintptr_t)ch->chunk_data;
                    dump_ib(fd, seq, ib->va_start, ib->ib_bytes / 4, 0);
                } else {
                    uint32_t h2[4] = {(uint32_t)fd, (uint32_t)seq, ch->chunk_id, ch->length_dw};
                    rec(4, h2, 4, (const uint32_t *)(uintptr_t)ch->chunk_data, ch->length_dw);
                }
            }
        }
        pthread_mutex_unlock(&mu);
    }
    if (nosync_on && nimps && IS(req, DRM_AMDGPU_CS)) {
        union drm_amdgpu_cs *cs = arg; int key = K(fd);
        const uint64_t *cp = (const uint64_t *)(uintptr_t)cs->in.chunks;
        struct drm_amdgpu_bo_list_in *bl = NULL;
        for (uint32_t c = 0; c < cs->in.num_chunks; c++) {
            struct drm_amdgpu_cs_chunk *ch = (void *)(uintptr_t)cp[c];
            if (ch->chunk_id == AMDGPU_CHUNK_ID_BO_HANDLES) { bl = (void *)(uintptr_t)ch->chunk_data; break; }
        }
        if (bl && bl->bo_number && bl->bo_info_size == sizeof(struct drm_amdgpu_bo_list_entry)) {
            const struct drm_amdgpu_bo_list_entry *e = (const void *)(uintptr_t)bl->bo_info_ptr;
            if (ns_cap < bl->bo_number) { ns_cap = bl->bo_number + 64; ns_buf = realloc(ns_buf, ns_cap * sizeof *ns_buf); }
            uint32_t n = 0;
            for (uint32_t i = 0; i < bl->bo_number; i++) {
                int drop = 0;
                for (int j = 0; j < nimps; j++) if (imps[j].key == key && imps[j].handle == e[i].bo_handle) { drop = 1; break; }
                if (!drop) ns_buf[n++] = e[i];
            }
            if (n != bl->bo_number && n > 0) {
                const uint64_t sp = bl->bo_info_ptr; const uint32_t sn = bl->bo_number;
                bl->bo_info_ptr = (uintptr_t)ns_buf; bl->bo_number = n;
                int r2 = real_ioctl(fd, req, arg);
                bl->bo_info_ptr = sp; bl->bo_number = sn;
                __sync_fetch_and_add(&st_ns_sub, 1); __sync_fetch_and_add(&st_ns_drop, sn - n);
                return r2;
            }
            __sync_fetch_and_add(&st_ns_same, 1);
        } else __sync_fetch_and_add(&st_ns_nolist, 1);
    }
    int r = real_ioctl(fd, req, arg);
    if (r == 0 && NR(req) == 0x2e) {   /* DRM_IOCTL_PRIME_FD_TO_HANDLE: this device imported a buffer */
        struct drm_prime_handle *ph = arg; int key = K(fd), have = 0;
        pthread_mutex_lock(&mu);
        for (int j = 0; j < nimps; j++) if (imps[j].key == key && imps[j].handle == ph->handle) have = 1;
        if (!have && nimps < 64) imps[nimps++] = (imp_t){key, ph->handle};
        pthread_mutex_unlock(&mu);
    }
    if (r == 0 && NR(req) == 0x09) {   /* DRM_IOCTL_GEM_CLOSE: forget an import */
        struct drm_gem_close *gc = arg; int key = K(fd);
        pthread_mutex_lock(&mu);
        for (int j = 0; j < nimps; j++) if (imps[j].key == key && imps[j].handle == gc->handle) { imps[j] = imps[--nimps]; break; }
        pthread_mutex_unlock(&mu);
    }
    if (r == 0 && out) {
        if (IS(req, DRM_AMDGPU_GEM_CREATE)) {
            union drm_amdgpu_gem_create *g = arg;
            pthread_mutex_lock(&mu); bo_get(K(fd), g->out.handle)->size = g->in.bo_size; st_creates++; pthread_mutex_unlock(&mu);
        } else if (IS(req, DRM_AMDGPU_GEM_USERPTR)) {
            struct drm_amdgpu_gem_userptr *g = arg;
            pthread_mutex_lock(&mu); bo_t *b = bo_get(K(fd), g->handle); b->size = g->size; b->cpu = (void *)(uintptr_t)g->addr; st_creates++; pthread_mutex_unlock(&mu);
        } else if (IS(req, DRM_AMDGPU_GEM_MMAP)) {
            union drm_amdgpu_gem_mmap *g = arg;
            pthread_mutex_lock(&mu); bo_get(K(fd), g->in.handle)->mmap_off = g->out.addr_ptr; pthread_mutex_unlock(&mu);
        } else if (IS(req, DRM_AMDGPU_GEM_VA)) {
            struct drm_amdgpu_gem_va *v = arg;
            pthread_mutex_lock(&mu);
            if (v->operation == AMDGPU_VA_OP_MAP || v->operation == AMDGPU_VA_OP_REPLACE) {
                if (nmaps == cmaps) { cmaps = cmaps ? cmaps * 2 : 256; maps = realloc(maps, cmaps * sizeof *maps); }
                maps[nmaps++] = (map_t){K(fd), v->handle, v->va_address, v->offset_in_bo, v->map_size, v->flags}; st_vas++;
            } else if (v->operation == AMDGPU_VA_OP_UNMAP || v->operation == AMDGPU_VA_OP_CLEAR) {
                for (size_t i = 0; i < nmaps; i++)
                    if (maps[i].fd == K(fd) && maps[i].va == v->va_address) { maps[i] = maps[--nmaps]; break; }
            }
            pthread_mutex_unlock(&mu);
        } else if (NR(req) == 0x09) {   /* DRM_IOCTL_GEM_CLOSE */
            struct drm_gem_close *g = arg;
            pthread_mutex_lock(&mu);
            for (size_t i = 0; i < nbos; i++) if (bos[i].fd == K(fd) && bos[i].handle == g->handle) { if (bos[i].real) munmap(bos[i].real, (bos[i].maplen + 4095) & ~(uint64_t)4095); bos[i] = bos[--nbos]; break; }
            pthread_mutex_unlock(&mu);
        }
    }
    return r;
}
static void note_mmap(void *p, size_t l, int fd, off_t off) {
    if (p == MAP_FAILED || fd < 0 || !out || in_play) return;
    pthread_mutex_lock(&mu);
    int k = K(fd); for (size_t i = nbos; i-- > 0;) if (bos[i].fd == k && bos[i].mmap_off == (uint64_t)off && off) { if (bos[i].real) { munmap(bos[i].real, (bos[i].maplen + 4095) & ~(uint64_t)4095); bos[i].real = NULL; } bos[i].cpu = p; bos[i].maplen = l; st_mmaps++; break; }
    pthread_mutex_unlock(&mu);
}
void *mmap(void *a, size_t l, int pr, int fl, int fd, off_t off) { init_once(); void *p = real_mmap(a, l, pr, fl, fd, off); note_mmap(p, l, fd, off); return p; }
void *mmap64(void *a, size_t l, int pr, int fl, int fd, off64_t off) { init_once(); void *p = real_mmap64(a, l, pr, fl, fd, off); note_mmap(p, l, fd, off); return p; }
__attribute__((destructor)) static void fini(void) { if (shadow_on > 0) fprintf(stderr, "neotap: shadow lookups of RADV's mapping: found %llu, none %llu, several %llu\n", (unsigned long long)st_lk_found, (unsigned long long)st_lk_none, (unsigned long long)st_lk_many);
    if (shadow_on > 0) fprintf(stderr, "neotap: shadow left alone because: no cpu pointer %llu, RADV mapping not seen %llu, fd or alignment %llu, mmap ioctl %llu, other mmap offset %llu, map failed %llu, copy alloc failed %llu, contents differ %llu, mremap failed %llu, GPU may write it %llu\n", (unsigned long long)st_why[0], (unsigned long long)st_why[1], (unsigned long long)st_why[2], (unsigned long long)st_why[3], (unsigned long long)st_why[4], (unsigned long long)st_why[5], (unsigned long long)st_why[6], (unsigned long long)st_why[7], (unsigned long long)st_why[8], (unsigned long long)st_why[9]);
    if (st_ns_calls || nimps) fprintf(stderr, "neotap: no-wait submits %llu in %llu windows (imported buffers left out %llu, list unchanged %llu, no inline list %llu), imports known %d\n", (unsigned long long)st_ns_sub, (unsigned long long)st_ns_calls, (unsigned long long)st_ns_drop, (unsigned long long)st_ns_same, (unsigned long long)st_ns_nolist, nimps);
    if (out) { pthread_mutex_lock(&mu); fflush(out); if (shadow_on > 0) fprintf(stderr, "neotap: shadow IB buffers %llu (left alone %llu), pushed %llu dwords, readback checks ok %llu bad %llu, chain list overflows %llu\n", (unsigned long long)st_shadow, (unsigned long long)st_shadow_no, (unsigned long long)st_push_dw, (unsigned long long)st_vok, (unsigned long long)st_vfail, (unsigned long long)st_todo_over); if (nsub) fprintf(stderr, "neotap: prefetches removed %llu (real dma copies kept %llu), submits %llu creates %llu mmaps %llu va maps %llu (live bos %zu maps %zu) ib misses %llu\n", (unsigned long long)st_nopf, (unsigned long long)st_nopf_keep, (unsigned long long)nsub, (unsigned long long)st_creates, (unsigned long long)st_mmaps, (unsigned long long)st_vas, nbos, nmaps, (unsigned long long)st_miss); if (nsub && nopf_on > 0) fprintf(stderr, "neotap: prefetch scan %s: %llu dwords, %.1f ms total, %.1f us per submit\n", nopf_old > 0 ? "old" : "fast", (unsigned long long)st_scan_dw, st_scan_ns / 1e6, st_scan_ns / 1e3 / nsub); pthread_mutex_unlock(&mu); } }

/* ======================= Neolite replay ("neoplay") =======================
 * When the NEOTAP_PLAY file appears (llama-server idle, after the generation), replay the armed window per card:
 *   one = every captured COMPUTE-ring submit of that card, flattened into ONE IB, one submit, GPU timestamps around it
 *   each = the same submits one by one (RADV's split, but no CPU recording), GPU timestamps per submit
 * Shares RADV's GPU address space: libdrm hands back RADV's amdgpu device for the same render node.
 * The replay re-runs real model work on live buffers (KV/state get rewritten): timing only, the server is killed after. */
#include <amdgpu.h>
#define PKT3(op, cnt) ((3u << 30) | (((uint32_t)(cnt) & 0x3fff) << 16) | (((uint32_t)(op) & 0xff) << 8))
typedef struct { amdgpu_bo_handle bo; amdgpu_va_handle vah; uint64_t va, size; void *cpu; uint32_t kms; } pbuf_t;
static int pb_alloc(amdgpu_device_handle dev, pbuf_t *b, uint64_t size) {
    struct amdgpu_bo_alloc_request rq = {0}; rq.alloc_size = size = (size + 4095) & ~4095ull; rq.phys_alignment = 4096;
    rq.preferred_heap = AMDGPU_GEM_DOMAIN_GTT; b->size = size;
    if (amdgpu_bo_alloc(dev, &rq, &b->bo)) return -1;
    if (amdgpu_va_range_alloc(dev, amdgpu_gpu_va_range_general, size, 4096, 0, &b->va, &b->vah, 0)) return -2;
    if (amdgpu_bo_va_op(b->bo, 0, size, b->va, 0, AMDGPU_VA_OP_MAP)) return -3;
    if (amdgpu_bo_cpu_map(b->bo, &b->cpu)) return -4;
    if (amdgpu_bo_export(b->bo, amdgpu_bo_handle_type_kms, &b->kms)) return -5;
    memset(b->cpu, 0, size); return 0;
}
static void pb_free(pbuf_t *b) { amdgpu_bo_cpu_unmap(b->bo); amdgpu_bo_va_op(b->bo, 0, b->size, b->va, 0, AMDGPU_VA_OP_UNMAP); amdgpu_va_range_free(b->vah); amdgpu_bo_free(b->bo); }
static uint32_t *pw; static uint32_t pn;
static uint32_t n_pref, n_bar;
#define NDMAX 65536
static uint64_t dsb_va; static uint32_t nd, d_pgm[NDMAX], d_dim[NDMAX][3], d_thr[NDMAX][3], cur_pgm, cur_thr[3];
static void ts(uint64_t va);
static void put(const uint32_t *d, uint32_t n, int var) {   /* copy a flattened IB, optionally filtered */
    if (!var) { memcpy(pw + pn, d, n * 4); pn += n; return; }
    for (uint32_t i = 0; i < n;) {
        uint32_t h = d[i], t = h >> 30, len = 1;
        if (t == 3) len = ((h >> 16) & 0x3fff) + 2; else if (t == 0) len = ((h >> 16) & 0x3fff) + 2;
        if (i + len > n) len = n - i;
        if (t == 3 && ((h >> 8) & 0xff) == 0x50 && len >= 2 && ((d[i + 1] >> 20) & 3) == 3) { n_pref++; i += len; continue; }
        if (var == 2 && t == 3 && ((((h >> 8) & 0xff) == 0x46 && len >= 2 && (d[i + 1] & 0x3f) == 7) || ((h >> 8) & 0xff) == 0x58)) { n_bar++; i += len; continue; }
        memcpy(pw + pn, d + i, len * 4); pn += len;
        if (var == 3 && t == 3) {
            uint32_t op = (h >> 8) & 0xff;
            if (op == 0x76 && len >= 3) {   /* SET_SH_REG: track COMPUTE_PGM_LO (0xB830) and NUM_THREAD_X/Y/Z (0xB81C..) */
                for (uint32_t r = 0; r + 2 < len; r++) {
                    uint32_t reg = 0xB000 + (d[i + 1] + r) * 4, v = d[i + 2 + r];
                    if (reg == 0xB830) cur_pgm = v;
                    if (reg >= 0xB81C && reg <= 0xB824) cur_thr[(reg - 0xB81C) / 4] = v & 0x3ff;
                }
            }
            if (op == 0x15 && len >= 4 && nd < NDMAX) {   /* DISPATCH_DIRECT: note it, then stamp its end */
                d_pgm[nd] = cur_pgm; for (int q = 0; q < 3; q++) { d_dim[nd][q] = d[i + 1 + q]; d_thr[nd][q] = cur_thr[q]; }
                ts(dsb_va + 8ull * nd); nd++;
            }
        }
        i += len;
    }
}
static void P(uint32_t v) { pw[pn++] = v; }
static void ts(uint64_t va) { P(PKT3(0x49, 5)); P(0x28 | (5u << 8)); P(3u << 29); P((uint32_t)va); P((uint32_t)(va >> 32)); P(0); P(0); }
static void pad8(void) { unsigned k = (8 - (pn & 7)) & 7; if (!k) return; if (k == 1) k = 9; P(PKT3(0x10, k - 2)); for (unsigned i = 0; i < k - 1; i++) P(0); }
static int cmpu(const void *a, const void *b) { uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b; return x < y ? -1 : x > y; }
static double wall_us(void) { return now_ns() / 1e3; }

static int submit_wait(amdgpu_device_handle dev, amdgpu_context_handle ctx, uint64_t ibva, uint32_t ndw,
                       struct drm_amdgpu_bo_list_entry *bl, uint32_t nbl) {
    struct drm_amdgpu_cs_chunk_ib ib = {0}; ib.va_start = ibva; ib.ib_bytes = ndw * 4; ib.ip_type = AMDGPU_HW_IP_COMPUTE;
    struct drm_amdgpu_bo_list_in bli = {0}; bli.operation = ~0u; bli.list_handle = ~0u; bli.bo_number = nbl;
    bli.bo_info_size = sizeof *bl; bli.bo_info_ptr = (uintptr_t)bl;
    struct drm_amdgpu_cs_chunk ch[2] = {{AMDGPU_CHUNK_ID_IB, sizeof ib / 4, (uintptr_t)&ib},
                                        {AMDGPU_CHUNK_ID_BO_HANDLES, sizeof bli / 4, (uintptr_t)&bli}};
    uint64_t seq = 0;
    int r = amdgpu_cs_submit_raw2(dev, ctx, 0, 2, ch, &seq);
    if (r) return r;
    struct amdgpu_cs_fence f = {0}; f.context = ctx; f.ip_type = AMDGPU_HW_IP_COMPUTE; f.fence = seq;
    uint32_t exp = 0; r = amdgpu_cs_query_fence_status(&f, 3000000000ull, 0, &exp);
    return r ? r : (exp ? 0 : -62);
}

static void *play_thread(void *u) {
    (void)u; in_play = 1;
    struct stat st;
    for (;;) { usleep(200000); if (stat(play, &st) == 0) break; }
    char op[PATH_MAX]; snprintf(op, sizeof op, "%s.out", play);
    FILE *o = fopen(op, "w"); if (!o) o = stderr;
    pthread_mutex_lock(&mu);
    int keys[32], nk = 0;
    for (size_t i = 0; i < ncaps; i++) { int k = caps[i].key, s = 0; for (int j = 0; j < nk; j++) s |= keys[j] == k; if (!s && nk < 32) keys[nk++] = k; }
    fprintf(o, "neoplay: %zu captured submits, %d cards, window %.3f ms\n", ncaps, nk,
            ncaps ? (caps[ncaps - 1].t_ns - caps[0].t_ns) / 1e6 : 0.0);
    double sum_one = 0, sum_each = 0, sum_nopf = 0, sum_nobar = 0;
    for (int ki = 0; ki < nk; ki++) {
        int key = keys[ki], fd = -1; uint32_t tot = 0, ncomp = 0, ngfx = 0, gfxdw = 0, nbl = 0, cbl = 0;
        struct drm_amdgpu_bo_list_entry *bl = NULL;
        for (size_t i = 0; i < ncaps; i++) {
            cap_t *c = &caps[i]; if (c->key != key) continue; fd = c->fd;
            int comp = 0; for (uint32_t j = 0; j < c->nib; j++) { if (c->ib[j].ip == AMDGPU_HW_IP_COMPUTE) { tot += c->ib[j].ndw; comp = 1; } else gfxdw += c->ib[j].ndw; }
            if (comp) ncomp++; else ngfx++;
            for (uint32_t j = 0; j < c->nbo; j++) { if (nbl == cbl) { cbl = cbl ? cbl * 2 : 1024; bl = realloc(bl, cbl * sizeof *bl); } bl[nbl++] = c->bo[j]; }
        }
        int bus = (fd >= 0 && fd < 4096) ? (fdbus[fd] & 0xff) : -1;
        /* dedupe BO list by handle (entry starts with the handle) */
        qsort(bl, nbl, sizeof *bl, cmpu);
        uint32_t u2 = 0; for (uint32_t i = 0; i < nbl; i++) if (!u2 || bl[u2 - 1].bo_handle != bl[i].bo_handle) bl[u2++] = bl[i];
        nbl = u2;
        amdgpu_device_handle dev; uint32_t maj, min;
        if (amdgpu_device_initialize(fd, &maj, &min, &dev)) { fprintf(o, "bus %02x: device init failed\n", bus); continue; }
        struct amdgpu_gpu_info gi; amdgpu_query_gpu_info(dev, &gi); double mhz = gi.gpu_counter_freq / 1000.0;
        fprintf(o, "bus %02x: %u compute submits (%u dw flattened), %u gfx-ring submits skipped (%u dw), %u BOs in lists, shared dev fd %d (radv fd %d)\n",
                bus, ncomp, tot, ngfx, gfxdw, nbl, amdgpu_device_get_fd(dev), fd);
        pbuf_t ibb, tsb, dsb; int e1 = pb_alloc(dev, &ibb, (uint64_t)(tot * 3 + 64 + ncomp * 32) * 4), e2 = pb_alloc(dev, &tsb, (ncomp * 2 + 8) * 8), e3 = pb_alloc(dev, &dsb, NDMAX * 8);
        if (e1 || e2 || e3) { fprintf(o, "bus %02x: alloc failed %d %d %d\n", bus, e1, e2, e3); amdgpu_device_deinitialize(dev); continue; }
        dsb_va = dsb.va;
        bl = realloc(bl, (nbl + 2) * sizeof *bl);
        bl = realloc(bl, (nbl + 3) * sizeof *bl);
        bl[nbl++] = (struct drm_amdgpu_bo_list_entry){ibb.kms, 0}; bl[nbl++] = (struct drm_amdgpu_bo_list_entry){tsb.kms, 0}; bl[nbl++] = (struct drm_amdgpu_bo_list_entry){dsb.kms, 0};
        amdgpu_context_handle ctx; amdgpu_cs_ctx_create(dev, &ctx);
        /* ONE: all compute submits back to back in one IB */
        pw = ibb.cpu; pn = 0; ts(tsb.va);
        for (size_t i = 0; i < ncaps; i++) { cap_t *c = &caps[i]; if (c->key != key) continue;
            for (uint32_t j = 0; j < c->nib; j++) if (c->ib[j].ip == AMDGPU_HW_IP_COMPUTE) { memcpy(pw + pn, c->ib[j].dw, c->ib[j].ndw * 4); pn += c->ib[j].ndw; } }
        ts(tsb.va + 8); pad8();
        uint32_t one_dw = pn; double best = 1e18, bw = 0; int bad = 0;
        for (int rep = 0; rep < 8 && !bad; rep++) {
            memset(tsb.cpu, 0, 16);
            double w0 = wall_us(); int r = submit_wait(dev, ctx, ibb.va, one_dw, bl, nbl); double w1 = wall_us();
            if (r) { fprintf(o, "bus %02x: ONE submit/fence error %d -> stop\n", bus, r); bad = 1; break; }
            const volatile uint64_t *t = tsb.cpu; double g = (t[1] - t[0]) / mhz;
            if (g < best) { best = g; bw = w1 - w0; }
        }
        if (!bad) { fprintf(o, "bus %02x: ONE  gpu %.3f ms (best of 8), wall %.3f ms\n", bus, best / 1000, bw / 1000); sum_one += best; }
        /* EACH: the same submits one by one; var 0 = as RADV built them, var 1 = no shader prefetch DMAs */
        for (int var = 0; var < 4 && !bad; var++) {
          n_pref = 0; n_bar = 0;
            double g_sum = 0, w0 = wall_us(); uint32_t k = 0;
            for (size_t i = 0; i < ncaps && !bad; i++) { cap_t *c = &caps[i]; if (c->key != key) continue;
                int comp = 0; pw = ibb.cpu; pn = 0; nd = 0; cur_pgm = 0; ts(tsb.va + 16 * k);
                for (uint32_t j = 0; j < c->nib; j++) if (c->ib[j].ip == AMDGPU_HW_IP_COMPUTE) { put(c->ib[j].dw, c->ib[j].ndw, var); comp = 1; }
                if (!comp) continue;
                ts(tsb.va + 16 * k + 8); pad8();
                if (submit_wait(dev, ctx, ibb.va, pn, bl, nbl)) { fprintf(o, "bus %02x: EACH error at %u\n", bus, k); bad = 1; break; }
                const volatile uint64_t *t = (const volatile uint64_t *)tsb.cpu + 2 * k; double gg = (t[1] - t[0]) / mhz; g_sum += gg; k++;
                if (var == 0) fprintf(o, "S %02x %llu %llu %.2f\n", bus, (unsigned long long)c->seq, (unsigned long long)c->t_ns, gg);
                if (var == 3) { const volatile uint64_t *dt = dsb.cpu; uint64_t prev = t[0];
                    for (uint32_t q = 0; q < nd; q++) { uint64_t e = dt[q]; fprintf(o, "D %02x %u %u %.2f %08x %u %u %u %u %u %u\n", bus, k, q, e > prev ? (e - prev) / mhz : 0.0, d_pgm[q],
                        d_dim[q][0], d_dim[q][1], d_dim[q][2], d_thr[q][0], d_thr[q][1], d_thr[q][2]); if (e > prev) prev = e; } }
            }
            double w1 = wall_us();
            if (!bad) { fprintf(o, "bus %02x: EACH%s gpu %.3f ms summed over %u submits, wall %.3f ms (prefetches dropped %u, barriers dropped %u)\n", bus, var == 3 ? "-stamped" : var == 2 ? "-nobar" : var ? "-nopf" : "", g_sum / 1000, k, (w1 - w0) / 1000, n_pref, n_bar); if (var == 3) {} else if (var == 2) sum_nobar += g_sum; else if (var) sum_nopf += g_sum; else sum_each += g_sum; }
        }
        fflush(o);
        amdgpu_cs_ctx_free(ctx); pb_free(&ibb); pb_free(&tsb); pb_free(&dsb); free(bl); amdgpu_device_deinitialize(dev);
    }
    fprintf(o, "neoplay TOTAL over cards: ONE %.3f ms GPU, EACH %.3f ms GPU, EACH-nopf %.3f ms GPU, EACH-nobar %.3f ms GPU (results garbage)\nNEOPLAY_DONE\n", sum_one / 1000, sum_each / 1000, sum_nopf / 1000, sum_nobar / 1000);
    if (o != stderr) fclose(o);
    pthread_mutex_unlock(&mu);
    unlink(play);
    return NULL;
}
