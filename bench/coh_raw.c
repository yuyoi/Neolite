/* coh_raw: producer/consumer coherence test as a raw PM4 IB (see coh_common.h for the pattern).
 * Same submit path as raw_bench. One IB holds `steps` dispatches that ping-pong between two buffers.
 *
 * Sync between steps:
 *   full = CS_PARTIAL_FLUSH + invalidate TC L1 + K$   (no L2 flush: this is the claim under test)
 *   pf   = CS_PARTIAL_FLUSH only                      (expected to fail: stale L1)
 *   none = nothing                                    (expected to fail: race)
 * CU placement, through COMPUTE_STATIC_THREAD_MGMT_SE0..3:
 *   all   = every step may use every CU (what Vulkan does)
 *   split = even steps run ONLY on CU set P, odd steps ONLY on CU set Q (P and Q are disjoint
 *           halves of the active CUs). So every read is of data written by the other set, and each
 *           set's L1 still holds the same addresses from two steps earlier. This is the hard case
 *           for "L1 invalidate is enough".
 * After the last step: CS_PARTIAL_FLUSH + full L2 writeback/invalidate, then the CPU checks.
 *
 * --vram puts both data buffers in CPU-visible VRAM instead of system RAM (GTT). Run 1 was in GTT,
 * so its times were bound by the x1 riser, not by the card.
 *
 * --replay: per-token cost instead (see coh_common.h), compute ring, sync full, all CUs. For k = 100..2000:
 *   rebuild = build the whole IB on the CPU every token, then submit (raw, but no replay)
 *   replay  = build the IB once; every token rewrite the 9 argument dwords of EVERY dispatch in place
 *             (an upper bound: a real token changes a few), then resubmit the same IB
 *
 * Usage: ./coh_raw --dump       (prints one IB per ring, opens no device)
 *        PB_PCI_BUS=07 ./coh_raw --replay [--tokens T] [--n N] [--vram]
 *        PB_PCI_BUS=07 ./coh_raw [--smoke] [--vram] [--reps R] [--steps N] [--shader coh_shader.o]
 */
#include "coh_common.h"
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

/* ---- PM4 (GFX8), same values as raw_bench.c (those ran correctly on an RX 470) ---- */
#define PKT3(op, cnt) ((3u << 30) | (((uint32_t)(cnt) & 0x3fff) << 16) | (((uint32_t)(op) & 0xff) << 8))
#define PKT3_SHADER_TYPE_COMPUTE (1u << 1)
#define OP_NOP              0x10
#define OP_DISPATCH_DIRECT  0x15
#define OP_SURFACE_SYNC     0x43
#define OP_EVENT_WRITE      0x46
#define OP_ACQUIRE_MEM      0x58
#define OP_SET_SH_REG       0x76
#define SH_REG_BASE         0xB000
#define EV_CS_PARTIAL_FLUSH 0x07
#define EVENT_INDEX(x)      ((uint32_t)(x) << 8)
#define COHER_TC_WB    (1u << 18)
#define COHER_TCL1     (1u << 22)
#define COHER_TC       (1u << 23)
#define COHER_KCACHE   (1u << 27)
#define COHER_ICACHE   (1u << 29)
#define R_COMPUTE_START_X                0xB810
#define R_COMPUTE_NUM_THREAD_X           0xB81C
#define R_COMPUTE_PGM_LO                 0xB830
#define R_COMPUTE_PGM_RSRC1              0xB848
#define R_COMPUTE_RESOURCE_LIMITS        0xB854
#define R_COMPUTE_STATIC_THREAD_MGMT_SE0 0xB858
#define R_COMPUTE_TMPRING_SIZE           0xB860
#define R_COMPUTE_STATIC_THREAD_MGMT_SE2 0xB864
#define R_COMPUTE_USER_DATA_0            0xB900
#define DISPATCH_INITIATOR ((1u << 0) | (1u << 2) | (1u << 6))
#define RSRC1 ((1u << 0) | (3u << 6) | (0xC0u << 12) | (1u << 21))
/* RSRC2: USER_SGPR = 9 (two V#, n-1), TGID_X_EN (workgroup id x arrives in s9) */
#define RSRC2 ((9u << 1) | (1u << 7))

typedef struct {
    amdgpu_bo_handle bo;
    amdgpu_va_handle vah;
    uint64_t va, size;
    void *cpu;
} buf_t;

typedef struct {
    const char *name;
    uint32_t ip;
    int mec;
} ring_t;

static amdgpu_device_handle dev;
static uint32_t *ib;
static unsigned ndw, ib_cap;
static buf_t ibb, shb, bufA, bufB;
static amdgpu_context_handle ctx;
static amdgpu_bo_list_handle bolist;
static uint32_t cu_all[4], cu_p[4], cu_q[4];
static int split_ok;
#define MAX_STEPS 2048
static unsigned patch_off[MAX_STEPS]; /* IB dword index of each dispatch's USER_DATA payload */
static uint32_t g_ud[2][9];

static inline void E(uint32_t v) {
    if (ndw >= ib_cap) { fprintf(stderr, "IB overflow\n"); exit(1); }
    ib[ndw++] = v;
}

static void set_sh(uint32_t reg, unsigned n, const uint32_t *v) {
    E(PKT3(OP_SET_SH_REG, n));
    E((reg - SH_REG_BASE) >> 2);
    for (unsigned i = 0; i < n; i++) E(v[i]);
}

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

static void pad8(void) {
    unsigned k = (8 - (ndw & 7)) & 7;
    if (!k) return;
    if (k == 1) k = 9;
    E(PKT3(OP_NOP, k - 2));
    for (unsigned i = 0; i < k - 1; i++) E(0);
}

static void cu_masks(const uint32_t m[4]) {
    set_sh(R_COMPUTE_STATIC_THREAD_MGMT_SE0, 2, &m[0]);
    set_sh(R_COMPUTE_STATIC_THREAD_MGMT_SE2, 2, &m[2]);
}

static void vsharp(const buf_t *b, uint32_t n, uint32_t v[4]) {
    v[0] = (uint32_t)b->va;
    v[1] = (uint32_t)(b->va >> 32) & 0xffff;
    v[2] = n * 4;
    v[3] = 0x00027FAC;
}

/* sync: 0 none, 1 pf, 2 full.  split: 0 all CUs, 1 alternate P/Q per step */
static void build_ib(const ring_t *r, uint32_t n, int steps, int sync, int split) {
    ndw = 0;
    int mec = r->mec;
    cache_inv(mec, COHER_ICACHE | COHER_KCACHE | COHER_TCL1 | COHER_TC | COHER_TC_WB);

    uint32_t zero3[3] = {0, 0, 0}, threads[3] = {64, 1, 1}, zero1[1] = {0};
    uint32_t pgm[2] = {(uint32_t)(shb.va >> 8), (uint32_t)(shb.va >> 40)};
    uint32_t rsrc[2] = {RSRC1, RSRC2};
    set_sh(R_COMPUTE_START_X, 3, zero3);
    set_sh(R_COMPUTE_NUM_THREAD_X, 3, threads);
    set_sh(R_COMPUTE_PGM_LO, 2, pgm);
    set_sh(R_COMPUTE_PGM_RSRC1, 2, rsrc);
    set_sh(R_COMPUTE_RESOURCE_LIMITS, 1, zero1);
    set_sh(R_COMPUTE_TMPRING_SIZE, 1, zero1);
    cu_masks(cu_all);

    uint32_t (*ud)[9] = g_ud;
    vsharp(&bufA, n, &ud[0][0]); vsharp(&bufB, n, &ud[0][4]); ud[0][8] = n - 1; /* even step: A -> B */
    vsharp(&bufB, n, &ud[1][0]); vsharp(&bufA, n, &ud[1][4]); ud[1][8] = n - 1; /* odd step:  B -> A */
    for (int k = 0; k < steps; k++) {
        if (split) cu_masks((k & 1) ? cu_q : cu_p);
        patch_off[k] = ndw + 2;
        set_sh(R_COMPUTE_USER_DATA_0, 9, ud[k & 1]);
        E(PKT3(OP_DISPATCH_DIRECT, 3) | PKT3_SHADER_TYPE_COMPUTE);
        E(n / 64); E(1); E(1); E(DISPATCH_INITIATOR);
        if (k < steps - 1) {
            if (sync >= 1) cs_partial_flush();
            if (sync == 2) cache_inv(mec, COHER_TCL1 | COHER_KCACHE);
        }
    }
    /* end: wait, then push everything to memory for the CPU check, and leave all CUs enabled */
    cs_partial_flush();
    cache_inv(mec, COHER_TCL1 | COHER_TC | COHER_TC_WB);
    cu_masks(cu_all);
    pad8();
}

static void buf_alloc(buf_t *b, uint64_t size, int vram) {
    struct amdgpu_bo_alloc_request req = {0};
    req.alloc_size = size;
    req.phys_alignment = 4096;
    req.preferred_heap = vram ? AMDGPU_GEM_DOMAIN_VRAM : AMDGPU_GEM_DOMAIN_GTT;
    if (vram) req.flags = AMDGPU_GEM_CREATE_CPU_ACCESS_REQUIRED;
    b->size = size;
    CHK(amdgpu_bo_alloc(dev, &req, &b->bo));
    CHK(amdgpu_va_range_alloc(dev, amdgpu_gpu_va_range_general, size, 4096, 0, &b->va, &b->vah, 0));
    CHK(amdgpu_bo_va_op(b->bo, 0, size, b->va, 0, AMDGPU_VA_OP_MAP));
    CHK(amdgpu_bo_cpu_map(b->bo, &b->cpu));
    memset(b->cpu, 0, size);
}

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

static size_t load_text(const char *path, uint8_t **out) {
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); fprintf(stderr, "build it: make coh_shader.o\n"); exit(1); }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *d = malloc(sz > 0 ? sz : 1);
    if (sz <= 0 || fread(d, 1, sz, f) != (size_t)sz) { fprintf(stderr, "short read %s\n", path); exit(1); }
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

/* Split each shader engine's active CUs into two disjoint sets, alternating bits. */
static void make_cu_sets(const struct amdgpu_gpu_info *gi) {
    split_ok = 1;
    int total = 0;
    for (int se = 0; se < 4; se++) {
        uint32_t act = (gi->cu_bitmap[se][0] & 0xffff) | ((gi->cu_bitmap[se][1] & 0xffff) << 16);
        cu_all[se] = 0xffffffff;
        cu_p[se] = cu_q[se] = 0;
        int k = 0;
        for (int b = 0; b < 32; b++)
            if (act & (1u << b)) { if (k++ & 1) cu_q[se] |= 1u << b; else cu_p[se] |= 1u << b; }
        total += k;
        /* an engine with CUs must keep at least one CU in each set */
        if (k == 1 || (k >= 2 && (!cu_p[se] || !cu_q[se]))) split_ok = 0;
    }
    if (total < 4) split_ok = 0;
    printf("# CU sets: active %08x %08x %08x %08x\n#          P      %08x %08x %08x %08x\n"
           "#          Q      %08x %08x %08x %08x   split modes %s\n",
           (gi->cu_bitmap[0][0] & 0xffff) | ((gi->cu_bitmap[0][1] & 0xffff) << 16),
           (gi->cu_bitmap[1][0] & 0xffff) | ((gi->cu_bitmap[1][1] & 0xffff) << 16),
           (gi->cu_bitmap[2][0] & 0xffff) | ((gi->cu_bitmap[2][1] & 0xffff) << 16),
           (gi->cu_bitmap[3][0] & 0xffff) | ((gi->cu_bitmap[3][1] & 0xffff) << 16),
           cu_p[0], cu_p[1], cu_p[2], cu_p[3], cu_q[0], cu_q[1], cu_q[2], cu_q[3],
           split_ok ? "ON" : "OFF (CU bitmap not usable)");
}

static double submit_wait(const ring_t *r, uint32_t n) {
    struct amdgpu_cs_ib_info ibi = {0};
    ibi.ib_mc_address = ibb.va;
    ibi.size = ndw;
    struct amdgpu_cs_request req = {0};
    req.ip_type = r->ip;
    req.ring = 0;
    req.resources = bolist;
    req.number_of_ibs = 1;
    req.ibs = &ibi;
    double t0 = now_us();
    CHK(amdgpu_cs_submit(ctx, 0, &req, 1));
    struct amdgpu_cs_fence f = {0};
    f.context = ctx;
    f.ip_type = r->ip;
    f.ring = 0;
    f.fence = req.seq_no;
    uint32_t expired = 0;
    int e = amdgpu_cs_query_fence_status(&f, FENCE_TIMEOUT_NS, 0, &expired);
    double t1 = now_us();
    if (e || !expired) {
        uint32_t state = 0, hangs = 0;
        amdgpu_cs_query_reset_state(ctx, &state, &hangs);
        fprintf(stderr, "\nFENCE %s on raw %s ring, n=%u (err %d, reset state %u, hangs %u).\n"
                        "The kernel will reset the ring after its lockup timeout. Check: sudo dmesg | tail -30\n",
                e ? "ERROR" : "TIMEOUT (5 s)", r->name, n, e, state, hangs);
        _exit(2);
    }
    return t1 - t0;
}

/* rebuild: 1 = build the IB every token, 0 = build once and patch the dispatch arguments every token */
static void replay(const ring_t *r, int rebuild, uint32_t n, int k, int tokens) {
    double *prep = calloc(tokens, sizeof(double)), *sub = calloc(tokens, sizeof(double)),
           *tot = calloc(tokens, sizeof(double));
    int bad = 0;
    if (!rebuild) build_ib(r, n, k, 2, 0);
    for (int t = -1; t < tokens; t++) { /* t = -1 is a warmup */
        alarm(WATCHDOG_S);
        coh_init(bufA.cpu, bufB.cpu, n);
        double t0 = now_us();
        if (rebuild) build_ib(r, n, k, 2, 0);
        else
            for (int s = 0; s < k; s++) memcpy(&ib[patch_off[s]], g_ud[s & 1], sizeof g_ud[0]);
        double t1 = now_us();
        double w = submit_wait(r, n);
        uint64_t b = coh_check(bufA.cpu, bufB.cpu, n, k);
        if (t >= 0) { prep[t] = t1 - t0; sub[t] = w; tot[t] = t1 - t0 + w; bad += b != 0; }
    }
    replay_row("raw", "full", rebuild ? "rebuild IB" : "replay IB", n, k, median(prep, tokens), median(sub, tokens),
               median(tot, tokens), bad, tokens);
    free(prep); free(sub); free(tot);
}

static void run(const ring_t *r, int sync, int split, int reps, int steps) {
    static const char *const sn[] = {"none", "pf", "full"};
    double *wall = calloc(reps, sizeof(double));
    for (int s = 0; s < NSIZES; s++) {
        uint32_t n = SIZES[s];
        int bad_reps = 0;
        uint64_t bad_elems = 0;
        for (int i = -1; i < reps; i++) { /* i = -1 is a warmup */
            alarm(WATCHDOG_S);
            coh_init(bufA.cpu, bufB.cpu, n);
            build_ib(r, n, steps, sync, split);
            double w = submit_wait(r, n);
            uint64_t bad = coh_check(bufA.cpu, bufB.cpu, n, steps);
            if (i >= 0) { wall[i] = w; bad_reps += bad != 0; bad_elems += bad; }
        }
        coh_row("raw", r->name, sn[sync], split ? "split" : "all", n, steps, median(wall, reps), bad_reps, reps,
                bad_elems, sync != 2);
    }
    free(wall);
}

static const char *op_name(uint32_t op) {
    switch (op) {
    case OP_NOP: return "NOP";
    case OP_DISPATCH_DIRECT: return "DISPATCH_DIRECT";
    case OP_SURFACE_SYNC: return "SURFACE_SYNC";
    case OP_EVENT_WRITE: return "EVENT_WRITE";
    case OP_ACQUIRE_MEM: return "ACQUIRE_MEM";
    case OP_SET_SH_REG: return "SET_SH_REG";
    default: return "???";
    }
}

/* --dump: 2 steps, sync full, split, fake VAs and fake CU sets. Opens no device. */
static int dump_ibs(void) {
    static uint32_t mem[1024];
    ib = mem; ib_cap = 1024;
    shb.va = 0x0000000100000000ull; bufA.va = 0x0000000100800000ull; bufB.va = 0x0000000101000000ull;
    for (int se = 0; se < 4; se++) { cu_all[se] = 0xffffffff; cu_p[se] = 0x55; cu_q[se] = 0xaa; }
    ring_t rings[2] = { {"graphics", AMDGPU_HW_IP_GFX, 0}, {"compute", AMDGPU_HW_IP_COMPUTE, 1} };
    for (int r = 0; r < 2; r++) {
        build_ib(&rings[r], 4096, 2, 2, 1);
        printf("== %s ring IB, n=4096, 2 steps, sync full, CUs split, %u dwords\n", rings[r].name, ndw);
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
    int smoke = 0, reps = 10, steps = 64, vram = 0, do_replay = 0, tokens = 50;
    uint32_t rn = REPLAY_N;
    const char *shader = "coh_shader.o";
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--dump")) return dump_ibs();
        if (!strcmp(argv[i], "--smoke")) smoke = 1;
        else if (!strcmp(argv[i], "--vram")) vram = 1;
        else if (!strcmp(argv[i], "--replay")) do_replay = 1;
        else if (!strcmp(argv[i], "--tokens") && i + 1 < argc) tokens = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--n") && i + 1 < argc) rn = (uint32_t)atoi(argv[++i]);
        else if (!strcmp(argv[i], "--reps") && i + 1 < argc) reps = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--steps") && i + 1 < argc) steps = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--shader") && i + 1 < argc) shader = argv[++i];
        else { fprintf(stderr, "usage: PB_PCI_BUS=07 %s [--dump] [--smoke] [--vram] [--reps R] [--steps N] [--shader coh_shader.o] [--replay [--tokens T] [--n N]]\n", argv[0]); return 1; }
    }
    if (reps < 1) reps = 1;
    if (steps < 1) steps = 1;
    if (steps > MAX_STEPS) steps = MAX_STEPS;
    if (tokens < 1) tokens = 1;
    if (rn < 64 || rn > MAX_N || rn % 64) { fprintf(stderr, "--n must be a multiple of 64, 64..%u\n", MAX_N); return 1; }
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
    printf("# raw: %s, asic 0x%04x, family VI, %u CUs, drm %u.%u, shader %zu bytes\n", bdf, gi.asic_id,
           gi.cu_active_number, maj, min, code_sz);
    make_cu_sets(&gi);

    ib_cap = 96 * 1024; /* dwords; 2048 steps, full, split needs ~68k */
    buf_alloc(&ibb, ib_cap * 4, 0);
    buf_alloc(&shb, 4096, 0);
    buf_alloc(&bufA, (uint64_t)MAX_N * 4, vram);
    buf_alloc(&bufB, (uint64_t)MAX_N * 4, vram);
    printf("# raw buffers: %s\n", vram ? "VRAM (CPU-visible)" : "GTT (system RAM, reached over the riser)");
    ib = ibb.cpu;
    if (code_sz > 4096 - 256) { fprintf(stderr, "shader too big\n"); return 1; }
    memcpy(shb.cpu, code, code_sz);

    CHK(amdgpu_cs_ctx_create(dev, &ctx));
    amdgpu_bo_handle bos[4] = {ibb.bo, shb.bo, bufA.bo, bufB.bo};
    CHK(amdgpu_bo_list_create(dev, 4, bos, NULL, &bolist));

    ring_t rings[2] = { {"graphics", AMDGPU_HW_IP_GFX, 0}, {"compute", AMDGPU_HW_IP_COMPUTE, 1} };

    if (do_replay) {
        printf("# replay on raw compute ring: %d tokens (+1 warmup) per row, median per token, fence timeout 5 s\n",
               tokens);
        replay_header();
        for (int j = 0; j < NREPLAY_K; j++) {
            replay(&rings[1], 1, rn, REPLAY_K[j], tokens);
            replay(&rings[1], 0, rn, REPLAY_K[j], tokens);
        }
    } else if (smoke) {
        /* 4096 uints, 2 steps, full sync. First all CUs, then the split masks (the new part). */
        for (int i = 0; i < 2; i++)
            for (int sp = 0; sp <= split_ok; sp++) {
                uint32_t n = 4096;
                coh_init(bufA.cpu, bufB.cpu, n);
                build_ib(&rings[i], n, 2, 2, sp);
                double w = submit_wait(&rings[i], n);
                uint64_t bad = coh_check(bufA.cpu, bufB.cpu, n, 2);
                const uint32_t *a = bufA.cpu;
                printf("SMOKE coh raw %s %s: A[0]=%u A[%u]=%u (want 2 %u), %llu wrong -> %s, wall %.1f us\n",
                       rings[i].name, sp ? "split" : "all", a[0], n - 1, a[n - 1], n + 1,
                       (unsigned long long)bad, bad ? "FAIL" : "PASS", w);
                if (bad) { fprintf(stderr, "smoke failed: stop here\n"); return 4; }
            }
    } else {
        printf("# reps %d (+1 warmup), %d steps per submit, fence timeout 5 s\n", reps, steps);
        coh_header();
        for (int i = 0; i < 2; i++) {
            run(&rings[i], 2, 0, reps, steps);
            if (split_ok) run(&rings[i], 2, 1, reps, steps);
            run(&rings[i], 1, 0, reps, steps);
            if (split_ok) run(&rings[i], 1, 1, reps, steps);
            run(&rings[i], 0, 0, reps, steps);
        }
    }

    amdgpu_bo_list_destroy(bolist);
    amdgpu_cs_ctx_free(ctx);
    buf_t *all[4] = {&ibb, &shb, &bufA, &bufB};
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
