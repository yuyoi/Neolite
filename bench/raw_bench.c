/* raw_bench: the same N tiny dispatches, but as a hand-built PM4 IB submitted
 * straight through the normal amdgpu kernel driver with libdrm_amdgpu.
 * No Vulkan, no Mesa. amdgpu stays loaded, so a bad IB = ring timeout +
 * GPU reset by the kernel, not a dead box.
 *
 * GFX8 (Polaris) packet sequence, following Mesa RADV / radeonsi (si_cmd_buffer.c,
 * si_emit_cache_flush, radv_emit_dispatch_packets) and Linux gfx_v8_0.c:
 *   start:  cache invalidate (I$, K$, TC L1, TC L2) -> EOP timestamp
 *           SET_SH_REG compute state (PGM, RSRC1/2, NUM_THREAD, CU masks, ...)
 *   each:   SET_SH_REG USER_DATA_0..3 (V#) -> DISPATCH_DIRECT 1,1,1 -> barrier
 *   end:    CS_PARTIAL_FLUSH -> EOP timestamp  (kernel adds its own fence after)
 * Barrier modes (between dispatches only, like llama.cpp):
 *   full = CS_PARTIAL_FLUSH + invalidate TC L1 + K$   (about what RADV emits)
 *   pf   = CS_PARTIAL_FLUSH only                      (may read stale L1)
 *   none = nothing                                    (dispatches overlap: races, floor)
 *
 * Usage: ./raw_bench --dump        (prints the IBs, no device opened, zero GPU risk)
 *        PB_PCI_BUS=07 ./raw_bench [--smoke] [--reps R] [--shader shader.o]
 */
#include "common.h"
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <libgen.h>
#include <limits.h>
#include <amdgpu.h>
#include <amdgpu_drm.h>

#ifndef EM_AMDGPU
#define EM_AMDGPU 224
#endif

#define CHK(x) do { int r_ = (x); if (r_) { \
    fprintf(stderr, "%s:%d: %s -> %d (%s)\n", __FILE__, __LINE__, #x, r_, strerror(-r_)); exit(1); } } while (0)

/* ---- PM4 (GFX8) ---- */
#define PKT3(op, cnt) ((3u << 30) | (((uint32_t)(cnt) & 0x3fff) << 16) | (((uint32_t)(op) & 0xff) << 8))
#define PKT3_SHADER_TYPE_COMPUTE (1u << 1)
#define OP_NOP              0x10
#define OP_DISPATCH_DIRECT  0x15
#define OP_SURFACE_SYNC     0x43
#define OP_EVENT_WRITE      0x46
#define OP_EVENT_WRITE_EOP  0x47
#define OP_RELEASE_MEM      0x49
#define OP_ACQUIRE_MEM      0x58
#define OP_SET_SH_REG       0x76
#define SH_REG_BASE         0xB000

#define EV_CS_PARTIAL_FLUSH    0x07
#define EV_BOTTOM_OF_PIPE_TS   0x28
#define EVENT_INDEX(x)         ((uint32_t)(x) << 8)
#define EOP_DATA_SEL_TIMESTAMP (3u << 29)

/* CP_COHER_CNTL */
#define COHER_TC_WB    (1u << 18)
#define COHER_TCL1     (1u << 22)
#define COHER_TC       (1u << 23)
#define COHER_KCACHE   (1u << 27)
#define COHER_ICACHE   (1u << 29)

/* compute SH registers (byte addresses) */
#define R_COMPUTE_START_X               0xB810
#define R_COMPUTE_NUM_THREAD_X          0xB81C
#define R_COMPUTE_PGM_LO                0xB830
#define R_COMPUTE_PGM_RSRC1             0xB848
#define R_COMPUTE_RESOURCE_LIMITS       0xB854
#define R_COMPUTE_STATIC_THREAD_MGMT_SE0 0xB858
#define R_COMPUTE_TMPRING_SIZE          0xB860
#define R_COMPUTE_STATIC_THREAD_MGMT_SE2 0xB864
#define R_COMPUTE_USER_DATA_0           0xB900

/* COMPUTE_DISPATCH_INITIATOR: COMPUTE_SHADER_EN | FORCE_START_AT_000 | ORDER_MODE (as RADV, gfx7+) */
#define DISPATCH_INITIATOR ((1u << 0) | (1u << 2) | (1u << 6))

/* RSRC1: VGPRS=(8-1)/4=1, SGPRS=(32-1)/8=3 (generous, covers VCC), FLOAT_MODE=0xC0, DX10_CLAMP */
#define RSRC1 ((1u << 0) | (3u << 6) | (0xC0u << 12) | (1u << 21))
/* RSRC2: USER_SGPR=4, no scratch, no TGID, TIDIG_COMP_CNT=0 (v0 = tid.x), no LDS */
#define RSRC2 (4u << 1)

typedef struct {
    amdgpu_bo_handle bo;
    amdgpu_va_handle vah;
    uint64_t va, size;
    void *cpu;
} buf_t;

static amdgpu_device_handle dev;
static uint32_t *ib;
static unsigned ndw, ib_cap;

static inline void E(uint32_t v) {
    if (ndw >= ib_cap) { fprintf(stderr, "IB overflow\n"); exit(1); }
    ib[ndw++] = v;
}

static void set_sh(uint32_t reg, unsigned n, const uint32_t *v) {
    E(PKT3(OP_SET_SH_REG, n));
    E((reg - SH_REG_BASE) >> 2);
    for (unsigned i = 0; i < n; i++) E(v[i]);
}

/* Mesa si_emit_acquire_mem: ACQUIRE_MEM on MEC, SURFACE_SYNC on the GFX8 ME. */
static void cache_inv(int mec, uint32_t cntl) {
    if (mec) {
        E(PKT3(OP_ACQUIRE_MEM, 5) | PKT3_SHADER_TYPE_COMPUTE);
        E(cntl); E(0xffffffff); E(0xff); E(0); E(0); E(0x0A);
    } else {
        E(PKT3(OP_SURFACE_SYNC, 3));
        E(cntl); E(0xffffffff); E(0); E(0x0A);
    }
}

static void cs_partial_flush(void) {
    E(PKT3(OP_EVENT_WRITE, 0));
    E(EV_CS_PARTIAL_FLUSH | EVENT_INDEX(4));
}

/* 64-bit GPU clock to va at bottom of pipe. Mesa si_cs_emit_write_event_eop (GFX8). */
static void eop_timestamp(int mec, uint64_t va) {
    uint32_t ev = EV_BOTTOM_OF_PIPE_TS | EVENT_INDEX(5);
    if (mec) {
        E(PKT3(OP_RELEASE_MEM, 5));
        E(ev); E(EOP_DATA_SEL_TIMESTAMP);
        E((uint32_t)va); E((uint32_t)(va >> 32)); E(0); E(0);
    } else {
        E(PKT3(OP_EVENT_WRITE_EOP, 4));
        E(ev); E((uint32_t)va);
        E(((uint32_t)(va >> 32) & 0xffff) | EOP_DATA_SEL_TIMESTAMP);
        E(0); E(0);
    }
}

/* Pad to a multiple of 8 dwords with one multi-dword NOP (avoids the 1-dw 0xffff1000 form). */
static void pad8(void) {
    unsigned k = (8 - (ndw & 7)) & 7;
    if (!k) return;
    if (k == 1) k = 9;
    E(PKT3(OP_NOP, k - 2));
    for (unsigned i = 0; i < k - 1; i++) E(0);
}

static void buf_alloc(buf_t *b, uint64_t size) {
    struct amdgpu_bo_alloc_request req = {0};
    req.alloc_size = size;
    req.phys_alignment = 4096;
    req.preferred_heap = AMDGPU_GEM_DOMAIN_GTT;
    b->size = size;
    CHK(amdgpu_bo_alloc(dev, &req, &b->bo));
    CHK(amdgpu_va_range_alloc(dev, amdgpu_gpu_va_range_general, size, 4096, 0, &b->va, &b->vah, 0));
    CHK(amdgpu_bo_va_op(b->bo, 0, size, b->va, 0, AMDGPU_VA_OP_MAP));
    CHK(amdgpu_bo_cpu_map(b->bo, &b->cpu));
    memset(b->cpu, 0, size);
}

/* Find the amdgpu render node on PCI bus `bus` via sysfs, without opening any other node
 * (a rig may also hold a card on another driver that we must not poke). */
static int open_render_node(int bus, char *bdf_out) {
    for (int m = 128; m < 192; m++) {
        char p[PATH_MAX], real[PATH_MAX];
        snprintf(p, sizeof p, "/sys/class/drm/renderD%d/device/driver", m);
        if (!realpath(p, real) || strcmp(basename(real), "amdgpu")) continue;
        snprintf(p, sizeof p, "/sys/class/drm/renderD%d/device", m);
        if (!realpath(p, real)) continue;
        unsigned dom, b, d, f;
        if (sscanf(basename(real), "%x:%x:%x.%x", &dom, &b, &d, &f) != 4 || (int)b != bus) continue;
        snprintf(p, sizeof p, "/dev/dri/renderD%d", m);
        int fd = open(p, O_RDWR | O_CLOEXEC);
        if (fd < 0) { perror(p); exit(1); }
        snprintf(bdf_out, PATH_MAX, "%.32s (%.64s)", basename(real), p);
        return fd;
    }
    fprintf(stderr, "no amdgpu render node on PCI bus %02x\n", bus);
    exit(1);
}

/* Read the .text of the assembled shader.o (ELF64, EM_AMDGPU). */
static size_t load_text(const char *path, uint8_t **out) {
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); fprintf(stderr, "build it: make shader.o\n"); exit(1); }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *d = malloc(sz);
    if (fread(d, 1, sz, f) != (size_t)sz) { fprintf(stderr, "short read %s\n", path); exit(1); }
    fclose(f);
    Elf64_Ehdr *eh = (Elf64_Ehdr *)d;
    if (sz < (long)sizeof *eh || memcmp(eh->e_ident, ELFMAG, SELFMAG) || eh->e_ident[EI_CLASS] != ELFCLASS64 ||
        eh->e_machine != EM_AMDGPU) { fprintf(stderr, "%s: not an AMDGPU ELF64 object\n", path); exit(1); }
    Elf64_Shdr *sh = (Elf64_Shdr *)(d + eh->e_shoff);
    const char *names = (const char *)(d + sh[eh->e_shstrndx].sh_offset);
    for (int i = 0; i < eh->e_shnum; i++) {
        if (strcmp(names + sh[i].sh_name, ".text")) continue;
        size_t n = sh[i].sh_size;
        *out = malloc(n);
        memcpy(*out, d + sh[i].sh_offset, n);
        free(d);
        return n;
    }
    fprintf(stderr, "%s: no .text\n", path);
    exit(1);
}

typedef struct {
    const char *name;
    uint32_t ip;
    int mec;
} ring_t;

static buf_t ibb, shb, datab, tsb;
static amdgpu_context_handle ctx;
static amdgpu_bo_list_handle bolist;
static double counter_mhz; /* GPU clock counter, MHz; 0 = unknown */

/* V# for GFX8: base, stride 0, num_records = bytes, DST_SEL XYZW, NUM_FORMAT FLOAT, DATA_FORMAT 32 */
static void vsharp(uint32_t v[4]) {
    v[0] = (uint32_t)datab.va;
    v[1] = (uint32_t)(datab.va >> 32) & 0xffff;
    v[2] = NBUF * 4;
    v[3] = 0x00027FAC;
}

static void build_ib(const ring_t *r, int n, const char *sync) {
    ndw = 0;
    int mec = r->mec;
    cache_inv(mec, COHER_ICACHE | COHER_KCACHE | COHER_TCL1 | COHER_TC | COHER_TC_WB);
    eop_timestamp(mec, tsb.va);

    uint32_t zero3[3] = {0, 0, 0};
    uint32_t threads[3] = {64, 1, 1};
    uint32_t pgm[2] = {(uint32_t)(shb.va >> 8), (uint32_t)(shb.va >> 40)};
    uint32_t rsrc[2] = {RSRC1, RSRC2};
    uint32_t zero1[1] = {0};
    uint32_t allcu[2] = {0xffffffff, 0xffffffff};
    set_sh(R_COMPUTE_START_X, 3, zero3);
    set_sh(R_COMPUTE_NUM_THREAD_X, 3, threads);
    set_sh(R_COMPUTE_PGM_LO, 2, pgm);
    set_sh(R_COMPUTE_PGM_RSRC1, 2, rsrc);
    set_sh(R_COMPUTE_RESOURCE_LIMITS, 1, zero1);
    set_sh(R_COMPUTE_STATIC_THREAD_MGMT_SE0, 2, allcu);
    set_sh(R_COMPUTE_TMPRING_SIZE, 1, zero1);
    set_sh(R_COMPUTE_STATIC_THREAD_MGMT_SE2, 2, allcu);

    uint32_t v[4];
    vsharp(v);
    int full = !strcmp(sync, "full"), pf = !strcmp(sync, "pf");
    for (int i = 0; i < n; i++) {
        set_sh(R_COMPUTE_USER_DATA_0, 4, v); /* a real backend re-binds buffers per op */
        E(PKT3(OP_DISPATCH_DIRECT, 3) | PKT3_SHADER_TYPE_COMPUTE);
        E(1); E(1); E(1); E(DISPATCH_INITIATOR);
        if (i < n - 1) {
            if (full || pf) cs_partial_flush();
            if (full) cache_inv(mec, COHER_TCL1 | COHER_KCACHE);
        }
    }
    cs_partial_flush();
    eop_timestamp(mec, tsb.va + 8);
    pad8();
}

/* returns wall us (submit -> fence), fills submit us */
static double submit_wait(const ring_t *r, int n, double *sub_us) {
    struct amdgpu_cs_ib_info ibi = {0};
    ibi.ib_mc_address = ibb.va;
    ibi.size = ndw;
    struct amdgpu_cs_request req = {0};
    req.ip_type = r->ip;
    req.ring = 0;
    req.resources = bolist;
    req.number_of_ibs = 1;
    req.ibs = &ibi;
    double t1 = now_us();
    CHK(amdgpu_cs_submit(ctx, 0, &req, 1));
    double t2 = now_us();
    struct amdgpu_cs_fence f = {0};
    f.context = ctx;
    f.ip_type = r->ip;
    f.ring = 0;
    f.fence = req.seq_no;
    uint32_t expired = 0;
    int e = amdgpu_cs_query_fence_status(&f, FENCE_TIMEOUT_NS, 0, &expired);
    double t3 = now_us();
    if (e || !expired) {
        uint32_t state = 0, hangs = 0;
        amdgpu_cs_query_reset_state(ctx, &state, &hangs);
        fprintf(stderr, "\nFENCE %s on raw %s ring, N=%d (err %d, reset state %u, hangs %u).\n"
                        "The kernel will reset the ring after its lockup timeout. Check: sudo dmesg | tail -30\n",
                e ? "ERROR" : "TIMEOUT (2 s)", r->name, n, e, state, hangs);
        _exit(2); /* no cleanup: freeing BOs of a hung job can block */
    }
    *sub_us = t2 - t1;
    return t3 - t1;
}

static int check_result(int n) {
    const uint32_t *d = datab.cpu;
    for (int i = 0; i < NBUF; i++) if (d[i] != (uint32_t)n) return 1;
    return 0;
}

static double gpu_us(void) {
    const volatile uint64_t *t = tsb.cpu;
    if (!counter_mhz || !t[0] || !t[1] || t[1] < t[0]) return -1;
    return (double)(t[1] - t[0]) / counter_mhz;
}

static void run(const ring_t *r, const char *sync, int reps, int warm) {
    double wall_med[NNS], gpu_med[NNS];
    double *rec = calloc(reps, sizeof(double)), *sub = calloc(reps, sizeof(double));
    double *wall = calloc(reps, sizeof(double)), *gpu = calloc(reps, sizeof(double));
    for (int k = 0; k < NNS; k++) {
        int n = NS[k], bad = 0;
        for (int i = -warm; i < reps; i++) {
            alarm(WATCHDOG_S);
            memset(datab.cpu, 0, NBUF * 4);
            memset(tsb.cpu, 0, 16);
            double t0 = now_us();
            build_ib(r, n, sync);
            double t1 = now_us(), s;
            double w = submit_wait(r, n, &s);
            if (i >= 0) {
                rec[i] = t1 - t0; sub[i] = s; wall[i] = w; gpu[i] = gpu_us();
                bad += check_result(n);
            }
        }
        wall_med[k] = median(wall, reps);
        gpu_med[k] = gpu[0] >= 0 ? median(gpu, reps) : -1;
        print_row("raw", r->name, sync, n, median(rec, reps), median(sub, reps), wall_med[k], gpu_med[k], bad, reps);
    }
    print_marginal("raw", r->name, sync, wall_med, gpu_med);
    free(rec); free(sub); free(wall); free(gpu);
}

static const char *op_name(uint32_t op) {
    switch (op) {
    case OP_NOP: return "NOP";
    case OP_DISPATCH_DIRECT: return "DISPATCH_DIRECT";
    case OP_SURFACE_SYNC: return "SURFACE_SYNC";
    case OP_EVENT_WRITE: return "EVENT_WRITE";
    case OP_EVENT_WRITE_EOP: return "EVENT_WRITE_EOP";
    case OP_RELEASE_MEM: return "RELEASE_MEM";
    case OP_ACQUIRE_MEM: return "ACQUIRE_MEM";
    case OP_SET_SH_REG: return "SET_SH_REG";
    default: return "???";
    }
}

/* --dump: build the IB (N=2, sync full) for both rings with fake VAs and print it
 * packet by packet. Opens no device, touches no GPU: review it against Mesa first. */
static int dump_ibs(void) {
    static uint32_t mem[4096];
    ib = mem; ib_cap = 4096;
    shb.va = 0x0000000100000000ull; datab.va = 0x0000000100001000ull; tsb.va = 0x0000000100002000ull;
    ring_t rings[2] = { {"graphics", AMDGPU_HW_IP_GFX, 0}, {"compute", AMDGPU_HW_IP_COMPUTE, 1} };
    for (int r = 0; r < 2; r++) {
        build_ib(&rings[r], 2, "full");
        printf("== %s ring IB, N=2, sync full, %u dwords (fake VAs: shader %#llx data %#llx ts %#llx)\n",
               rings[r].name, ndw, (unsigned long long)shb.va, (unsigned long long)datab.va,
               (unsigned long long)tsb.va);
        for (unsigned i = 0; i < ndw;) {
            uint32_t h = ib[i];
            if ((h >> 30) != 3) { printf("%5u: %08x  NOT A TYPE-3 HEADER\n", i, h); return 1; }
            uint32_t op = (h >> 8) & 0xff, cnt = (h >> 16) & 0x3fff;
            printf("%5u: %08x  %-16s count %u%s |", i, h, op_name(op), cnt, (h & 2) ? " [compute]" : "");
            if (op == OP_SET_SH_REG) printf(" reg 0x%04X:", SH_REG_BASE + ib[i + 1] * 4);
            for (unsigned k = (op == OP_SET_SH_REG) ? 2 : 1; k <= cnt + 1 && i + k < ndw; k++)
                printf(" %08x", ib[i + k]);
            printf("\n");
            i += cnt + 2;
        }
    }
    return 0;
}

int main(int argc, char **argv) {
    int smoke = 0, reps = 30;
    const char *shader = "shader.o";
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--dump")) return dump_ibs();
        if (!strcmp(argv[i], "--smoke")) smoke = 1;
        else if (!strcmp(argv[i], "--reps") && i + 1 < argc) reps = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--shader") && i + 1 < argc) shader = argv[++i];
        else { fprintf(stderr, "usage: PB_PCI_BUS=07 %s [--smoke] [--reps R] [--shader shader.o]\n", argv[0]); return 1; }
    }
    if (reps < 1) reps = 1;
    watchdog_start();
    int bus = want_bus();

    uint8_t *code;
    size_t code_sz = load_text(shader, &code);

    char bdf[PATH_MAX];
    int fd = open_render_node(bus, bdf);
    uint32_t maj, min;
    CHK(amdgpu_device_initialize(fd, &maj, &min, &dev));
    struct amdgpu_gpu_info gi;
    CHK(amdgpu_query_gpu_info(dev, &gi));
    if (gi.family_id != AMDGPU_FAMILY_VI) {
        fprintf(stderr, "family_id %u is not VI/GFX8 (Polaris). Refusing: these packets are GFX8-only.\n", gi.family_id);
        return 1;
    }
    counter_mhz = gi.gpu_counter_freq / 1000.0; /* kHz -> MHz */
    printf("# raw: %s, asic 0x%04x, family VI, %u CUs, drm %u.%u, gpu counter %.1f MHz, shader %zu bytes\n",
           bdf, gi.asic_id, gi.cu_active_number, maj, min, counter_mhz, code_sz);

    ib_cap = 64 * 1024; /* dwords; N=1300 "full" on MEC needs ~26k */
    buf_alloc(&ibb, ib_cap * 4);
    buf_alloc(&shb, 4096);
    buf_alloc(&datab, 4096);
    buf_alloc(&tsb, 4096);
    ib = ibb.cpu;
    if (code_sz > 4096 - 256) { fprintf(stderr, "shader too big\n"); return 1; }
    memcpy(shb.cpu, code, code_sz); /* rest of the 4 KB stays mapped + zeroed: safe for I$ prefetch past s_endpgm */

    CHK(amdgpu_cs_ctx_create(dev, &ctx));
    amdgpu_bo_handle bos[4] = {ibb.bo, shb.bo, datab.bo, tsb.bo};
    CHK(amdgpu_bo_list_create(dev, 4, bos, NULL, &bolist));

    ring_t rings[2] = { {"compute", AMDGPU_HW_IP_COMPUTE, 1}, {"graphics", AMDGPU_HW_IP_GFX, 0} };
    const char *syncs[3] = {"full", "pf", "none"};

    if (smoke) {
        /* order: graphics ring first (Mesa's most-trodden path), then compute; one dispatch each */
        for (int i = 1; i >= 0; i--) {
            memset(datab.cpu, 0, NBUF * 4);
            build_ib(&rings[i], 1, "full");
            double s;
            double w = submit_wait(&rings[i], 1, &s);
            const uint32_t *d = datab.cpu;
            printf("SMOKE raw %s: d[0]=%u d[63]=%u (want 1 1) %s, wall %.1f us, gpu %.2f us\n", rings[i].name,
                   d[0], d[63], d[0] == 1 && d[63] == 1 ? "PASS" : "FAIL", w, gpu_us());
        }
    } else {
        printf("# reps %d (median), warmup 3, fence timeout 2 s, buffer %d uints, 1 workgroup x 64 threads per dispatch\n",
               reps, NBUF);
        print_header();
        for (int i = 0; i < 2; i++)
            for (int s = 0; s < 3; s++) run(&rings[i], syncs[s], reps, 3);
    }

    amdgpu_bo_list_destroy(bolist);
    amdgpu_cs_ctx_free(ctx);
    buf_t *all[4] = {&ibb, &shb, &datab, &tsb};
    for (int i = 0; i < 4; i++) {
        amdgpu_bo_cpu_unmap(all[i]->bo);
        amdgpu_bo_va_op(all[i]->bo, 0, all[i]->size, all[i]->va, 0, AMDGPU_VA_OP_UNMAP);
        amdgpu_va_range_free(all[i]->vah);
        amdgpu_bo_free(all[i]->bo);
    }
    amdgpu_device_deinitialize(dev);
    close(fd);
    return 0;
}
