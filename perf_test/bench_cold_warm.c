/* bench_cold_warm.c -- first touch vs repeated access, with fault counts.
 *
 * A benchmark that only reports the warm steady state hides the largest cost
 * a real workload pays once: the page fault that backs each page. This bench
 * makes the difference explicit on the same mapping:
 *
 *   cold fill  fresh anonymous mapping, write one byte per 64-byte line
 *   warm fill  same mapping, same stores, no new pages
 *   warm scan  read back every line (the region is larger than LLC, so most
 *              reads come from DRAM)
 *
 * The minimum time over runs is reported (OS noise is strictly additive) and
 * the minor/major fault counts come from getrusage around each phase.
 *
 * Build and run:
 *   make -C perf_test cold-warm-bench
 *   taskset -c 0 ./perf_test/bench_cold_warm --mb=64 --runs=5
 */
#include "mu_macros.h"

#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include "mu_bench.h"

#define COLD_WARM_MAX_RUNS 32

typedef struct phase_result
{
    double   ns;
    uint64_t minor_faults;
    uint64_t major_faults;
} phase_result;

static double now_ns(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC_RAW, &ts);
    return (double)ts.tv_sec * 1e9 + (double)ts.tv_nsec;
}

static void fill_lines(unsigned char *p, size_t bytes)
{
    size_t off;

    for (off = 0u; off < bytes; off += 64u)
        p[off] = (unsigned char)(off >> 12);

    MU_OPAQUE(p[bytes - 64u]);
}

static uint64_t scan_lines(const unsigned char *p, size_t bytes)
{
    uint64_t sum = 0u;
    size_t   off;

    for (off = 0u; off < bytes; off += 64u)
        sum += p[off];

    MU_OPAQUE(sum);
    return sum;
}

static uint64_t expected_sum(size_t bytes)
{
    uint64_t sum = 0u;
    size_t   off;

    for (off = 0u; off < bytes; off += 64u)
        sum += (unsigned char)(off >> 12);
    return sum;
}

static int cmp_u64(const void *a, const void *b)
{
    const uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;

    return (x < y) ? -1 : (x > y);
}

static uint64_t median_u64(uint64_t *v, int n)
{
    uint64_t copy[COLD_WARM_MAX_RUNS];

    memcpy(copy, v, sizeof(uint64_t) * (size_t)n);
    qsort(copy, (size_t)n, sizeof(uint64_t), cmp_u64);
    return copy[n / 2];
}

int main(int argc, char **argv)
{
    size_t bytes = (size_t)64u << 20;
    int    runs  = 5;
    int    i, r;
    long   page_size;

    for (i = 1; i < argc; ++i)
    {
        const char *a = argv[i];

        if (!strncmp(a, "--mb=", 5))        bytes = (size_t)atoi(a + 5) << 20;
        else if (!strncmp(a, "--runs=", 7)) runs = atoi(a + 7);
        else
        {
            fprintf(stderr, "usage: %s [--mb=64] [--runs=5]\n", argv[0]);
            return 2;
        }
    }
    if (runs < 1) runs = 1;
    else if (runs > COLD_WARM_MAX_RUNS) runs = COLD_WARM_MAX_RUNS;
    if (bytes < (size_t)1u << 20) bytes = (size_t)1u << 20;

    page_size = sysconf(_SC_PAGESIZE);
    if (page_size <= 0) page_size = 4096;
    {
        const uint64_t expected = expected_sum(bytes);
        phase_result   cold   = { 0.0, 0, 0 };
        phase_result   warm   = { 0.0, 0, 0 };
        phase_result   scan   = { 0.0, 0, 0 };
        uint64_t       cmin[COLD_WARM_MAX_RUNS], cmaj[COLD_WARM_MAX_RUNS];

        for (r = 0; r < runs; ++r)
        {
            unsigned char *p;
            double         t0, t1, t2, t3;

            /* cold fill, warm fill, warm scan: one fresh mapping */
            p = (unsigned char *)mmap(NULL, bytes, PROT_READ | PROT_WRITE,
                                      MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
            if (p == MAP_FAILED) { perror("mmap"); return 1; }
            (void)madvise(p, bytes, MADV_NOHUGEPAGE);

            {
                mu_bench_os_counters c0, c1, c2, c3;

                (void)mu_bench_os_counters_now(&c0);
                t0 = now_ns();
                fill_lines(p, bytes);
                t1 = now_ns();
                (void)mu_bench_os_counters_now(&c1);

                fill_lines(p, bytes);
                t2 = now_ns();
                (void)mu_bench_os_counters_now(&c2);

                if (scan_lines(p, bytes) != expected)
                {
                    fprintf(stderr, "FAIL: scan checksum mismatch\n");
                    return 1;
                }
                t3 = now_ns();
                (void)mu_bench_os_counters_now(&c3);

                if (cold.ns == 0.0 || t1 - t0 < cold.ns) cold.ns = t1 - t0;
                if (warm.ns == 0.0 || t2 - t1 < warm.ns) warm.ns = t2 - t1;
                if (scan.ns == 0.0 || t3 - t2 < scan.ns) scan.ns = t3 - t2;
                cmin[r] = c1.minor_faults - c0.minor_faults;
                cmaj[r] = c1.major_faults - c0.major_faults;
                warm.minor_faults += c2.minor_faults - c1.minor_faults;
                warm.major_faults += c2.major_faults - c1.major_faults;
                scan.minor_faults += c3.minor_faults - c2.minor_faults;
                scan.major_faults += c3.major_faults - c2.major_faults;
            }

            (void)munmap(p, bytes);
        }

        cold.minor_faults = median_u64(cmin, runs);
        cold.major_faults = median_u64(cmaj, runs);
        warm.minor_faults /= (uint64_t)runs;
        warm.major_faults /= (uint64_t)runs;
        scan.minor_faults /= (uint64_t)runs;
        scan.major_faults /= (uint64_t)runs;

        {
            const size_t pages = bytes / (size_t)page_size;
            const size_t lines = bytes / 64u;

            printf("cold/warm first-touch  %zu MiB  %zu pages x %ld B  %zu lines  runs %d\n",
                   bytes >> 20, pages, page_size, lines, runs);
            printf("--------------------------------------------------------------------------\n");
            printf("  %-12s %12s %12s %10s %12s\n",
                   "phase", "min time", "ns/page", "GB/s", "min/maj faults");
            printf("  %-12s %10.3f ms %12.1f %10.2f %8llu/%llu\n",
                   "cold fill", cold.ns / 1e6, cold.ns / (double)pages,
                   (double)bytes / cold.ns,
                   (unsigned long long)cold.minor_faults,
                   (unsigned long long)cold.major_faults);
            printf("  %-12s %10.3f ms %12.1f %10.2f %8llu/%llu\n",
                   "warm fill", warm.ns / 1e6, warm.ns / (double)pages,
                   (double)bytes / warm.ns,
                   (unsigned long long)warm.minor_faults,
                   (unsigned long long)warm.major_faults);
            printf("  %-12s %10.3f ms %12.1f %10.2f %8llu/%llu\n",
                   "warm scan", scan.ns / 1e6, scan.ns / (double)pages,
                   (double)bytes / scan.ns,
                   (unsigned long long)scan.minor_faults,
                   (unsigned long long)scan.major_faults);
        }
    }

    {
        mu_bench_os_counters end;

        if (mu_bench_os_counters_now(&end))
            printf("  peak rss %.1f MiB\n", (double)end.max_rss_kb / 1024.0);
    }
    return 0;
}
