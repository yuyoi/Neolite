/* Shared by coh_vk and coh_raw: the producer/consumer coherence test.
 *
 * Two buffers A and B of n uints. Step k reads src, writes dst[i] = src[n-1-i] + 1,
 * then src and dst swap. Step 0 reads A and writes B. Every step consumes what the
 * previous step produced, read from the mirrored index, so a workgroup reads data
 * written by a far-away workgroup. A stale cache line, a missed write or a race
 * gives a wrong final value. After k steps the buffer written last holds
 *   f_k(i) = (k even ? i : n-1-i) + k          with f_0(i) = i
 * and the other buffer holds f_(k-1). Both are checked on the CPU. */
#pragma once
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <signal.h>
#include <time.h>
#include <unistd.h>

#define FENCE_TIMEOUT_NS 5000000000ull   /* 5 s per submit */
#define WATCHDOG_S 120

/* uints per buffer: 8, 16, 32, 64, 256 KB, 2 MB, 8 MB (x2 buffers). The small ones bracket the L1 size
 * (run 1: only 16 KB made the no-L1-invalidate mode fail); the big ones do not fit in the L2 cache. */
static const uint32_t SIZES[] = {1u << 11, 1u << 12, 1u << 13, 1u << 14, 1u << 16, 1u << 19, 1u << 21};
#define NSIZES 7
#define MAX_N (1u << 21)

static double now_us(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e6 + t.tv_nsec / 1e3;
}

static int cmp_d(const void *a, const void *b) {
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}
static double median(const double *v, int n) {
    double *c = malloc(n * sizeof *c);
    memcpy(c, v, n * sizeof *c);
    qsort(c, n, sizeof *c, cmp_d);
    double m = (n & 1) ? c[n / 2] : 0.5 * (c[n / 2 - 1] + c[n / 2]);
    free(c);
    return m;
}

static void on_alarm(int s) {
    (void)s;
    static const char msg[] =
        "\nWATCHDOG: no progress for 120 s -> exiting. Check: sudo dmesg | tail -30 "
        "(look for 'ring gfx/comp timeout' or 'GPU reset').\n";
    ssize_t w = write(2, msg, sizeof msg - 1);
    (void)w;
    _exit(3);
}
static void watchdog_start(void) {
    signal(SIGALRM, on_alarm);
    alarm(WATCHDOG_S);
}

static int want_bus(void) {
    const char *s = getenv("PB_PCI_BUS");
    if (!s || !*s) {
        fprintf(stderr, "Set PB_PCI_BUS=<pci bus in hex, e.g. 07> to pick ONE idle RX 470.\n");
        exit(1);
    }
    return (int)strtol(s, NULL, 16);
}

/* B starts as garbage that no correct run can produce, so a read of never-written data shows up. */
static void coh_init(uint32_t *a, uint32_t *b, uint32_t n) {
    for (uint32_t i = 0; i < n; i++) { a[i] = i; b[i] = 0xDEAD0000u ^ i; }
}

/* Returns the number of wrong elements in both buffers after `steps` steps (steps >= 1). */
static uint64_t coh_check(const uint32_t *a, const uint32_t *b, uint32_t n, int steps) {
    const uint32_t *last = (steps & 1) ? b : a;
    const uint32_t *prev = (steps & 1) ? a : b;
    uint32_t kl = (uint32_t)steps, kp = (uint32_t)steps - 1;
    uint64_t bad = 0;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t el = ((kl & 1) ? n - 1 - i : i) + kl;
        uint32_t ep = ((kp & 1) ? n - 1 - i : i) + kp;
        bad += last[i] != el;
        bad += prev[i] != ep;
    }
    return bad;
}

/* --replay: one "token" = k dependent dispatches (the coherence kernel, ping-pong) with a full sync
 * between them, sent as one submission. Dispatches per token to try, and the default size per buffer
 * (16 KB: the size where skipping the L1 invalidate failed, so the sync is doing real work). */
static const int REPLAY_K[] = {100, 500, 1000, 2000};
#define NREPLAY_K 4
#define REPLAY_N 4096u

static void replay_header(void) {
    printf("| path | sync | per token | n uints | dispatches/token | CPU prep us | submit+GPU us | total us/token "
           "| us/dispatch | bad tokens |\n");
    printf("|---|---|---|---|---|---|---|---|---|---|\n");
}

static void replay_row(const char *path, const char *sync, const char *how, uint32_t n, int k, double prep,
                       double sub, double tot, int bad, int tokens) {
    printf("| %s | %s | %s | %u | %d | %.1f | %.1f | %.1f | %.3f | %d/%d%s |\n", path, sync, how, n, k, prep, sub, tot,
           tot / k, bad, tokens, bad ? " (!!)" : "");
    fflush(stdout);
}

static void coh_header(void) {
    printf("| path | queue | sync | CUs | n uints | steps | wall us/step | bad reps | bad elements | result |\n");
    printf("|---|---|---|---|---|---|---|---|---|---|\n");
}

/* expect_fail: modes that are known-unsafe (no sync, or no L1 invalidate) */
static void coh_row(const char *path, const char *queue, const char *sync, const char *cus, uint32_t n, int steps,
                    double wall_us, int bad_reps, int reps, uint64_t bad_elems, int expect_fail) {
    printf("| %s | %s | %s | %s | %u | %d | %.2f | %d/%d | %llu | %s |\n", path, queue, sync, cus, n, steps,
           wall_us / steps, bad_reps, reps, (unsigned long long)bad_elems,
           !bad_reps ? "OK" : expect_fail ? "MISMATCH (unsafe mode, expected)" : "MISMATCH (!!)");
    fflush(stdout);
}
