/* iq4_raw: run the REAL Valight IQ4_XS matvec (RADV/ACO-compiled gfx803 code, pulled out with
 * vk_isa + isa2bin) through raw PM4 on one RX 470, no Vulkan. Checks y = W x against a CPU
 * double-precision reference and times N back-to-back dispatches.
 *
 * Register ABI, read from the ACO IR (p_startpgm) of valight_iq4xs.spv, spec {R=1,NCOLS=1,W=8,WGS=512}:
 *   s[0:1] ring offsets (unused, 0)   s2 descriptor set ptr (32-bit VA, hi = 0)
 *   s3..s7 push constants m, k, xstride, ystride, n      (USER_SGPR = 8)
 *   s8 tgid.x  s9 tgid.y  s10 tg_size  (s11 scratch offset, unused)
 *   descriptor set = 3 V# of 16 B: binding 0 = A (weights), 1 = x, 2 = y
 *   v0 = local id x; 512 threads = 8 waves; LDS 3072 B; 64 VGPRs, 112 SGPRs.
 *
 * Usage: PB_PCI_BUS=07 ./iq4_raw iq4xs_w8.bin [m k] [--ring gfx|compute] [--n N]
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <libgen.h>
#include <limits.h>
#include <math.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <amdgpu.h>
#include <amdgpu_drm.h>

#define CHK(x) do { int r_ = (x); if (r_) { fprintf(stderr, "%s:%d: %s -> %d (%s)\n", __FILE__, __LINE__, #x, r_, strerror(-r_)); exit(1); } } while (0)
#define FENCE_TIMEOUT_NS 2000000000ull

#define PKT3(op, cnt) ((3u << 30) | (((uint32_t)(cnt) & 0x3fff) << 16) | (((uint32_t)(op) & 0xff) << 8))
#define PKT3_SHADER_TYPE_COMPUTE (1u << 1)
#define OP_NOP 0x10
#define OP_DISPATCH_DIRECT 0x15
#define OP_SURFACE_SYNC 0x43
#define OP_EVENT_WRITE 0x46
#define OP_EVENT_WRITE_EOP 0x47
#define OP_RELEASE_MEM 0x49
#define OP_ACQUIRE_MEM 0x58
#define OP_SET_SH_REG 0x76
#define SH_REG_BASE 0xB000
#define EV_CS_PARTIAL_FLUSH 0x07
#define EV_BOTTOM_OF_PIPE_TS 0x28
#define EVENT_INDEX(x) ((uint32_t)(x) << 8)
#define EOP_DATA_SEL_TIMESTAMP (3u << 29)
#define COHER_TC_WB (1u << 18)
#define COHER_TCL1 (1u << 22)
#define COHER_TC (1u << 23)
#define COHER_KCACHE (1u << 27)
#define COHER_ICACHE (1u << 29)
#define R_COMPUTE_START_X 0xB810
#define R_COMPUTE_NUM_THREAD_X 0xB81C
#define R_COMPUTE_PGM_LO 0xB830
#define R_COMPUTE_PGM_RSRC1 0xB848
#define R_COMPUTE_RESOURCE_LIMITS 0xB854
#define R_COMPUTE_STATIC_THREAD_MGMT_SE0 0xB858
#define R_COMPUTE_TMPRING_SIZE 0xB860
#define R_COMPUTE_STATIC_THREAD_MGMT_SE2 0xB864
#define R_COMPUTE_USER_DATA_0 0xB900
#define DISPATCH_INITIATOR ((1u << 0) | (1u << 2) | (1u << 6))

/* RSRC1: VGPRS (64-1)/4 = 15, SGPRS (112-1)/8 = 13, FLOAT_MODE 0xC0, DX10_CLAMP */
#define RSRC1 ((15u << 0) | (13u << 6) | (0xC0u << 12) | (1u << 21))
/* RSRC2: USER_SGPR 8, TGID_X_EN, TGID_Y_EN, TG_SIZE_EN, TIDIG_COMP_CNT 0, LDS 3072 B / 512 = 6 */
#define RSRC2 ((8u << 1) | (1u << 7) | (1u << 8) | (1u << 10) | (6u << 15))

typedef struct { amdgpu_bo_handle bo; amdgpu_va_handle vah; uint64_t va, size; void *cpu; } buf_t;
static amdgpu_device_handle dev;
static uint32_t *ib; static unsigned ndw, ib_cap;
static inline void E(uint32_t v) { if (ndw >= ib_cap) { fprintf(stderr, "IB overflow\n"); exit(1); } ib[ndw++] = v; }
static void set_sh(uint32_t reg, unsigned n, const uint32_t *v) { E(PKT3(OP_SET_SH_REG, n)); E((reg - SH_REG_BASE) >> 2); for (unsigned i = 0; i < n; i++) E(v[i]); }
static void cache_inv(int mec, uint32_t cntl) {
    if (mec) { E(PKT3(OP_ACQUIRE_MEM, 5) | PKT3_SHADER_TYPE_COMPUTE); E(cntl); E(0xffffffff); E(0xff); E(0); E(0); E(0x0A); }
    else { E(PKT3(OP_SURFACE_SYNC, 3)); E(cntl); E(0xffffffff); E(0); E(0x0A); }
}
static void cs_partial_flush(void) { E(PKT3(OP_EVENT_WRITE, 0)); E(EV_CS_PARTIAL_FLUSH | EVENT_INDEX(4)); }
static void eop_timestamp(int mec, uint64_t va) {
    uint32_t ev = EV_BOTTOM_OF_PIPE_TS | EVENT_INDEX(5);
    if (mec) { E(PKT3(OP_RELEASE_MEM, 5)); E(ev); E(EOP_DATA_SEL_TIMESTAMP); E((uint32_t)va); E((uint32_t)(va >> 32)); E(0); E(0); }
    else { E(PKT3(OP_EVENT_WRITE_EOP, 4)); E(ev); E((uint32_t)va); E(((uint32_t)(va >> 32) & 0xffff) | EOP_DATA_SEL_TIMESTAMP); E(0); E(0); }
}
static void pad8(void) { unsigned k = (8 - (ndw & 7)) & 7; if (!k) return; if (k == 1) k = 9; E(PKT3(OP_NOP, k - 2)); for (unsigned i = 0; i < k - 1; i++) E(0); }

static void buf_alloc(buf_t *b, uint64_t size, int vram, int low32) {
    struct amdgpu_bo_alloc_request req = {0};
    req.alloc_size = size; req.phys_alignment = 4096;
    req.preferred_heap = vram ? AMDGPU_GEM_DOMAIN_VRAM : AMDGPU_GEM_DOMAIN_GTT;
    if (vram) req.flags = AMDGPU_GEM_CREATE_CPU_ACCESS_REQUIRED;
    b->size = size;
    CHK(amdgpu_bo_alloc(dev, &req, &b->bo));
    CHK(amdgpu_va_range_alloc(dev, amdgpu_gpu_va_range_general, size, 4096, 0, &b->va, &b->vah, low32 ? AMDGPU_VA_RANGE_32_BIT : 0));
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
        snprintf(bdf_out, 64, "%.20s", basename(real));
        return fd;
    }
    fprintf(stderr, "no amdgpu render node on PCI bus %02x\n", bus); exit(1);
}
static void vsharp(uint32_t *v, const buf_t *b) {
    v[0] = (uint32_t)b->va; v[1] = (uint32_t)(b->va >> 32) & 0xffff;
    v[2] = (uint32_t)b->size; v[3] = 0x00027FAC;
}
static double now_us(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e6 + t.tv_nsec / 1e3; }
static void on_alarm(int s) { (void)s; static const char m[] = "WATCHDOG\n"; if (write(2, m, sizeof m - 1)) {} _exit(3); }

/* ---- IQ4_XS on the CPU ---- */
static const int8_t KV[16] = {-127, -104, -83, -65, -49, -35, -22, -10, 1, 13, 25, 38, 53, 69, 89, 113};
static float h2f(uint16_t h) {
    uint32_t s = (h >> 15) & 1, e = (h >> 10) & 31, m = h & 1023, f;
    if (e == 0) { if (!m) f = s << 31; else { int k = -1; do { k++; m <<= 1; } while (!(m & 1024)); m &= 1023; f = (s << 31) | ((uint32_t)(127 - 15 - k) << 23) | (m << 13); } }
    else if (e == 31) f = (s << 31) | 0x7f800000 | (m << 13);
    else f = (s << 31) | ((e + 112) << 23) | (m << 13);
    float r; memcpy(&r, &f, 4); return r;
}
static uint16_t f2h(float x) { /* round-to-nearest for normal range only (test data) */
    uint32_t f; memcpy(&f, &x, 4);
    uint32_t s = (f >> 16) & 0x8000; int e = ((f >> 23) & 255) - 127 + 15; uint32_t m = f & 0x7fffff;
    if (e <= 0) return s; if (e >= 31) return s | 0x7c00;
    uint32_t h = s | (e << 10) | (m >> 13); if (m & 0x1000) h++; return h;
}
static uint64_t rng = 0x9E3779B97F4A7C15ull;
static uint32_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return (uint32_t)(rng >> 11); }

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: PB_PCI_BUS=07 %s code.bin [m k] [--ring gfx|compute] [--n N]\n", argv[0]); return 1; }
    signal(SIGALRM, on_alarm); alarm(120);
    unsigned m = 2048, k = 8192, N = 100; int mec = 1;
    int ai = 2;
    if (argc > 3 && argv[2][0] != '-') { m = atoi(argv[2]); k = atoi(argv[3]); ai = 4; }
    for (; ai < argc; ai++) {
        if (!strcmp(argv[ai], "--ring") && ai + 1 < argc) mec = strcmp(argv[++ai], "gfx") != 0;
        else if (!strcmp(argv[ai], "--n") && ai + 1 < argc) N = atoi(argv[++ai]);
    }
    if (m % 64 || k % 256) { fprintf(stderr, "m must be a multiple of 64, k of 256\n"); return 1; }
    const char *bs = getenv("PB_PCI_BUS"); if (!bs) { fprintf(stderr, "PB_PCI_BUS required\n"); return 1; }

    /* code */
    FILE *f = fopen(argv[1], "rb"); if (!f) { perror(argv[1]); return 1; }
    fseek(f, 0, SEEK_END); long csz = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *code = malloc(csz); if (fread(code, 1, csz, f) != (size_t)csz) return 1; fclose(f);

    char bdf[64]; int fd = open_render_node(strtoul(bs, 0, 16), bdf);
    uint32_t maj, min; CHK(amdgpu_device_initialize(fd, &maj, &min, &dev));
    struct amdgpu_gpu_info gi; CHK(amdgpu_query_gpu_info(dev, &gi));
    if (gi.family_id != AMDGPU_FAMILY_VI) { fprintf(stderr, "not a VI (GFX8) GPU, refusing\n"); return 1; }
    uint64_t freq_khz = gi.gpu_counter_freq; double cmhz = freq_khz / 1000.0;
    printf("# iq4_raw on %s, asic 0x%x, %u CUs, m %u k %u, ring %s\n", bdf, gi.asic_id, gi.cu_active_number, m, k, mec ? "compute" : "gfx");

    const unsigned nsb = k / 256, nrb = m / 64;
    buf_t shb, ab, xb, yb, dsb, tsb, ibb;
    buf_alloc(&shb, (csz + 4095) & ~4095ull, 0, 0);
    memcpy(shb.cpu, code, csz);
    uint64_t abytes = (uint64_t)nrb * nsb * 544 * 16;
    buf_alloc(&ab, abytes, 1, 0);
    buf_alloc(&xb, (k * 4 + 4095) & ~4095u, 1, 0);
    buf_alloc(&yb, (m * 4 + 4095) & ~4095u, 1, 0);
    buf_alloc(&dsb, 4096, 0, 1);
    buf_alloc(&tsb, 4096, 0, 0);
    ib_cap = 16 * 1024 + N * 64;
    buf_alloc(&ibb, ((uint64_t)ib_cap * 4 + 4095) & ~4095ull, 0, 0);
    ib = ibb.cpu;
    if (dsb.va >> 32) { fprintf(stderr, "descriptor set VA %llx not in low 4 GB\n", (unsigned long long)dsb.va); return 1; }

    /* random IQ4_XS weights, row-major blocks -> Valight layout; CPU reference */
    uint32_t *blk = malloc((size_t)m * nsb * 136);
    float *x = malloc(k * 4); double *ref = calloc(m, sizeof(double));
    for (unsigned i = 0; i < k; i++) x[i] = ((int)(rnd() % 20001) - 10000) / 10000.0f;
    uint32_t *A = ab.cpu; /* uvec4 units = 4 words */
    for (unsigned r = 0; r < m; r++) for (unsigned sb = 0; sb < nsb; sb++) {
        uint32_t *w = blk + ((size_t)r * nsb + sb) * 34;
        uint16_t d = f2h((float)((rnd() % 1000) + 1) / 400000.0f);
        uint16_t sh = rnd() & 0xffff;
        w[0] = d | ((uint32_t)sh << 16); w[1] = rnd();
        for (int i = 2; i < 34; i++) w[i] = rnd();
        /* CPU dot */
        const uint8_t *sl = (const uint8_t *)&w[1], *qs = (const uint8_t *)&w[2];
        double df = h2f(d), acc = 0;
        for (int j = 0; j < 8; j++) {
            int ls = ((sl[j / 2] >> (4 * (j % 2))) & 15) | (((sh >> (2 * j)) & 3) << 4);
            double dl = df * (ls - 32);
            for (int b = 0; b < 16; b++) {
                uint8_t q = qs[16 * j + b];
                acc += dl * KV[q & 15] * x[sb * 256 + 32 * j + b];
                acc += dl * KV[q >> 4] * x[sb * 256 + 32 * j + 16 + b];
            }
        }
        ref[r] += acc;
        /* Valight layout: chunk (rb*nsb+sb)*544 units; word i<32 -> unit chunk + (i/4)*64 + lane, comp i%4; words 32,33 -> uvec2 (chunk+512)*2 + lane */
        size_t chunk = ((size_t)(r / 64) * nsb + sb) * 544; unsigned lane = r % 64;
        for (int i = 0; i < 32; i++) A[(chunk + (i / 4) * 64 + lane) * 4 + (i % 4)] = w[i];
        A[((chunk + 512) * 2 + lane) * 2 + 0] = w[32];
        A[((chunk + 512) * 2 + lane) * 2 + 1] = w[33];
    }
    memcpy(xb.cpu, x, k * 4);
    uint32_t *ds = dsb.cpu; vsharp(ds + 0, &ab); vsharp(ds + 4, &xb); vsharp(ds + 8, &yb);

    amdgpu_context_handle ctx; CHK(amdgpu_cs_ctx_create(dev, &ctx));
    amdgpu_bo_handle bos[7] = {shb.bo, ab.bo, xb.bo, yb.bo, dsb.bo, tsb.bo, ibb.bo};
    amdgpu_bo_list_handle bl; CHK(amdgpu_bo_list_create(dev, 7, bos, 0, &bl));

    for (int pass = 0; pass < 2; pass++) {
        unsigned nd = pass ? N : 1;
        ndw = 0;
        memset(yb.cpu, 0xff, m * 4); memset(tsb.cpu, 0, 16);
        cache_inv(mec, COHER_ICACHE | COHER_KCACHE | COHER_TCL1 | COHER_TC | COHER_TC_WB);
        eop_timestamp(mec, tsb.va);
        uint32_t zero3[3] = {0, 0, 0}, threads[3] = {512, 1, 1};
        uint32_t pgm[2] = {(uint32_t)(shb.va >> 8), (uint32_t)(shb.va >> 40)};
        uint32_t rsrc[2] = {RSRC1, RSRC2}, zero1[1] = {0}, allcu[2] = {0xffffffff, 0xffffffff};
        set_sh(R_COMPUTE_START_X, 3, zero3);
        set_sh(R_COMPUTE_NUM_THREAD_X, 3, threads);
        set_sh(R_COMPUTE_PGM_LO, 2, pgm);
        set_sh(R_COMPUTE_PGM_RSRC1, 2, rsrc);
        set_sh(R_COMPUTE_RESOURCE_LIMITS, 1, zero1);
        set_sh(R_COMPUTE_STATIC_THREAD_MGMT_SE0, 2, allcu);
        set_sh(R_COMPUTE_TMPRING_SIZE, 1, zero1);
        set_sh(R_COMPUTE_STATIC_THREAD_MGMT_SE2, 2, allcu);
        uint32_t ud[8] = {0, 0, (uint32_t)dsb.va, m, k, 0 /* xstride */, m /* ystride */, 1 /* n */};
        for (unsigned i = 0; i < nd; i++) {
            set_sh(R_COMPUTE_USER_DATA_0, 8, ud);
            E(PKT3(OP_DISPATCH_DIRECT, 3) | PKT3_SHADER_TYPE_COMPUTE);
            E(nrb); E(1); E(1); E(DISPATCH_INITIATOR);
            if (i + 1 < nd) { cs_partial_flush(); cache_inv(mec, COHER_TCL1 | COHER_KCACHE); }
        }
        cs_partial_flush();
        cache_inv(mec, COHER_TC_WB | COHER_TC);
        eop_timestamp(mec, tsb.va + 8);
        pad8();

        struct amdgpu_cs_ib_info ibi = {0}; ibi.ib_mc_address = ibb.va; ibi.size = ndw;
        struct amdgpu_cs_request req = {0};
        req.ip_type = mec ? AMDGPU_HW_IP_COMPUTE : AMDGPU_HW_IP_GFX; req.resources = bl; req.number_of_ibs = 1; req.ibs = &ibi;
        double t0 = now_us();
        CHK(amdgpu_cs_submit(ctx, 0, &req, 1));
        struct amdgpu_cs_fence fe = {0}; fe.context = ctx; fe.ip_type = req.ip_type; fe.fence = req.seq_no;
        uint32_t exp = 0; int e = amdgpu_cs_query_fence_status(&fe, FENCE_TIMEOUT_NS, 0, &exp);
        double t1 = now_us();
        if (e || !exp) { fprintf(stderr, "FENCE %s (err %d). check: sudo dmesg | tail -30\n", e ? "ERROR" : "TIMEOUT", e); _exit(2); }
        const volatile uint64_t *ts = tsb.cpu;
        double gus = (ts[1] > ts[0]) ? (ts[1] - ts[0]) / cmhz : -1;
        const float *y = yb.cpu; double num = 0, den = 0, mx = 0; int bad = 0;
        for (unsigned r = 0; r < m; r++) {
            if (!isfinite(y[r])) { bad++; continue; }
            double dd = y[r] - ref[r]; num += dd * dd; den += ref[r] * ref[r]; if (fabs(dd) > mx) mx = fabs(dd);
        }
        double rel = den > 0 ? sqrt(num / den) : 0;
        printf("%s N=%u: gpu %.3f ms total, %.4f ms per matvec, wall %.3f ms | rel err %.2e max abs %.2e nonfinite %d -> %s\n",
               pass ? "TIME " : "CHECK", nd, gus / 1000, gus / 1000 / nd, (t1 - t0) / 1000, rel, mx, bad,
               (bad == 0 && rel < 1e-5) ? "PASS" : "FAIL");
        printf("  y[0..3] gpu %.6f %.6f %.6f %.6f  cpu %.6f %.6f %.6f %.6f\n", y[0], y[1], y[2], y[3], ref[0], ref[1], ref[2], ref[3]);
        if (!(bad == 0 && rel < 1e-5)) return 4;
    }
    double gb = (abytes + k * 4.0) / 1e9;
    (void)gb;
    printf("# weights %.1f MB\n", abytes / 1e6);
    return 0;
}
