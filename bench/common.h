/* Shared helpers for vk_bench and raw_bench. */
#pragma once
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <signal.h>
#include <time.h>
#include <unistd.h>

#define NBUF 64                 /* uints in the test buffer = one wave */
#define FENCE_TIMEOUT_NS 2000000000ull   /* 2 s per submit */
#define WATCHDOG_S 120          /* whole program */

static const int NS[] = {1, 100, 1300};
#define NNS 3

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
        "\nWATCHDOG: no progress for " "120" " s -> exiting. Check: sudo dmesg | tail -30 "
        "(look for 'ring gfx/comp timeout' or 'GPU reset').\n";
    ssize_t w = write(2, msg, sizeof msg - 1);
    (void)w;
    _exit(3);
}
static void watchdog_start(void) {
    signal(SIGALRM, on_alarm);
    alarm(WATCHDOG_S);
}

/* PB_PCI_BUS is required: we never guess a card (another one may be busy). */
static int want_bus(void) {
    const char *s = getenv("PB_PCI_BUS");
    if (!s || !*s) {
        fprintf(stderr, "Set PB_PCI_BUS=<pci bus in hex, e.g. 07> to pick ONE idle RX 470.\n"
                        "List: lspci -d 1002: | grep VGA   (never pick a card something else is using)\n");
        exit(1);
    }
    return (int)strtol(s, NULL, 16);
}

static void print_header(void) {
    printf("| path | queue | sync | N | rec us/disp | submit us | wall us/disp | gpu us/disp | result |\n");
    printf("|---|---|---|---|---|---|---|---|---|\n");
}

/* One row; gpu < 0 means not available. */
static void print_row(const char *path, const char *queue, const char *sync, int n,
                      double rec, double sub, double wall, double gpu, int bad, int reps) {
    char g[32];
    if (gpu >= 0) snprintf(g, sizeof g, "%.2f", gpu / n); else snprintf(g, sizeof g, "n/a");
    char res[48];
    if (!bad) snprintf(res, sizeof res, "OK %d/%d", reps, reps);
    else snprintf(res, sizeof res, "WRONG %d/%d%s", bad, reps,
                  strcmp(sync, "none") == 0 ? " (race, expected)" :
                  strcmp(sync, "pf") == 0 ? " (stale L1, possible)" : " (!!)");
    printf("| %s | %s | %s | %d | %.3f | %.1f | %.3f | %s | %s |\n",
           path, queue, sync, n, rec / n, sub, wall / n, g, res);
    fflush(stdout);
}

/* Marginal cost per extra dispatch = (t(1300) - t(1)) / 1299: removes fixed submit/fence cost. */
static void print_marginal(const char *path, const char *queue, const char *sync,
                           const double wall[NNS], const double gpu[NNS]) {
    double dn = NS[NNS - 1] - NS[0];
    char g[32] = "n/a";
    if (gpu[0] >= 0) snprintf(g, sizeof g, "%.3f", (gpu[NNS - 1] - gpu[0]) / dn);
    printf("SUMMARY %-4s %-8s %-7s marginal wall %.3f us/disp, gpu %s us/disp\n",
           path, queue, sync, (wall[NNS - 1] - wall[0]) / dn, g);
    fflush(stdout);
}
