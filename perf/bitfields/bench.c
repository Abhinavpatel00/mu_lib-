/* bitfields.c — benchmark: C bitfield structs vs explicit masks in hot arrays.
 *
 * The rule under test (mu_lib AGENTS.md, "Hot-row hygiene"):
 *   "no C bitfield structs in hot arrays (packing/signedness/RMW)"
 *
 * Build:
 *   cc -std=c11 -O3 -march=native -DNDEBUG -o bench bench.c
 *   cc -std=c11 -O3 -march=native -DNDEBUG -fno-tree-vectorize -o bench_novec bench.c
 * Run:
 *   taskset -c 0 ./bench [N] [reps]
 *
 * Every kernel has the signature double(void *data, size_t n) so the harness
 * can time them uniformly. All rows start logically identical in every variant.
 */
#define _GNU_SOURCE
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define F_ALIVE    (1u << 0)
#define F_VISIBLE  (1u << 1)
#define F_SELECTED (1u << 2)
#define F_DYNAMIC  (1u << 3)
#define F_LAYER_SHIFT 4
#define F_LAYER_MASK  0xFu
#define F_MAT_SHIFT   8
#define F_MAT_MASK    0xFFu

/* Logical layout: 4 bool flags + 4-bit layer + 8-bit material = 16 bits. */

typedef struct {
    uint32_t id;
    float x, y, z;
    unsigned alive : 1, visible : 1, selected : 1, dynamic : 1;
    unsigned layer : 4, material : 8;
} RowBitU; /* underlying unsigned int */

typedef struct {
    uint32_t id;
    float x, y, z;
    unsigned short alive : 1, visible : 1, selected : 1, dynamic : 1;
    unsigned short layer : 4, material : 8;
} RowBitUS; /* underlying unsigned short */

typedef struct {
    uint32_t id;
    float x, y, z;
    uint16_t flags;
} RowMask16;

typedef struct {
    float *x, *y, *z;
    uint16_t *flags;
} RowSoA;

typedef struct {
    uint32_t id;
    unsigned alive : 1, visible : 1, selected : 1, dynamic : 1;
    unsigned layer : 4, material : 8;
} HotBitU; /* compact 8-byte row */

typedef struct {
    uint32_t id;
    uint16_t flags;
} HotMask16; /* 8 bytes with padding */

typedef struct {
    uint32_t id;
    uint32_t flags;
} HotMask32; /* 8 bytes */

typedef struct {
    uint32_t *ids;
    uint16_t *flags;
} HotSoA;

typedef struct {
    uint32_t id;
    unsigned char alive : 1, visible : 1, selected : 1, dynamic : 1;
    unsigned char layer : 4;
} HotBit8;

typedef struct {
    uint32_t id;
    uint8_t flags;
} HotMask8;

static inline uint16_t pack_flags(unsigned alive, unsigned visible, unsigned selected,
                                  unsigned dynamic, unsigned layer, unsigned material) {
    return (uint16_t)((alive ? F_ALIVE : 0u) | (visible ? F_VISIBLE : 0u) |
                      (selected ? F_SELECTED : 0u) | (dynamic ? F_DYNAMIC : 0u) |
                      ((layer & F_LAYER_MASK) << F_LAYER_SHIFT) |
                      ((material & F_MAT_MASK) << F_MAT_SHIFT));
}

static inline uint8_t pack_flags8(unsigned alive, unsigned visible, unsigned selected,
                                  unsigned dynamic, unsigned layer) {
    return (uint8_t)((alive ? F_ALIVE : 0u) | (visible ? F_VISIBLE : 0u) |
                     (selected ? F_SELECTED : 0u) | (dynamic ? F_DYNAMIC : 0u) |
                     ((layer & F_LAYER_MASK) << F_LAYER_SHIFT));
}

#define NOINLINE __attribute__((noinline))

/* ======================== WIDE ROW (20 bytes) ======================== */

NOINLINE double read_row_bit(void *vp, size_t n) {
    const RowBitU *r = (const RowBitU *)vp;
    double acc = 0.0;
    for (size_t i = 0; i < n; i++) {
        if (r[i].visible) acc += (double)r[i].x;
        if (r[i].alive)   acc += (double)r[i].y;
        if (r[i].dynamic) acc += (double)r[i].z;
        acc += (double)(r[i].layer + r[i].material);
    }
    return acc;
}

NOINLINE double read_row_mask(void *vp, size_t n) {
    const RowMask16 *r = (const RowMask16 *)vp;
    double acc = 0.0;
    for (size_t i = 0; i < n; i++) {
        uint32_t f = r[i].flags;
        if (f & F_VISIBLE) acc += (double)r[i].x;
        if (f & F_ALIVE)   acc += (double)r[i].y;
        if (f & F_DYNAMIC) acc += (double)r[i].z;
        acc += (double)(((f >> F_LAYER_SHIFT) & F_LAYER_MASK) +
                        ((f >> F_MAT_SHIFT) & F_MAT_MASK));
    }
    return acc;
}

NOINLINE double read_row_soa(void *vp, size_t n) {
    const RowSoA *s = (const RowSoA *)vp;
    double acc = 0.0;
    for (size_t i = 0; i < n; i++) {
        uint32_t f = s->flags[i];
        if (f & F_VISIBLE) acc += (double)s->x[i];
        if (f & F_ALIVE)   acc += (double)s->y[i];
        if (f & F_DYNAMIC) acc += (double)s->z[i];
        acc += (double)(((f >> F_LAYER_SHIFT) & F_LAYER_MASK) +
                        ((f >> F_MAT_SHIFT) & F_MAT_MASK));
    }
    return acc;
}

NOINLINE double mutate_row_bit(void *vp, size_t n) {
    RowBitU *r = (RowBitU *)vp;
    double acc = 0.0;
    for (size_t i = 0; i < n; i++) {
        if (r[i].alive && r[i].dynamic) {
            r[i].selected = !r[i].selected;
            r[i].layer = (r[i].layer + 1u) & F_LAYER_MASK;
        }
        acc += r[i].visible ? (double)r[i].material : 0.0;
    }
    return acc;
}

NOINLINE double mutate_row_mask(void *vp, size_t n) {
    RowMask16 *r = (RowMask16 *)vp;
    double acc = 0.0;
    for (size_t i = 0; i < n; i++) {
        uint32_t f = r[i].flags;
        if ((f & (F_ALIVE | F_DYNAMIC)) == (F_ALIVE | F_DYNAMIC)) {
            f ^= F_SELECTED;
            f = (f & ~(F_LAYER_MASK << F_LAYER_SHIFT)) |
                (((((f >> F_LAYER_SHIFT) & F_LAYER_MASK) + 1u) & F_LAYER_MASK) << F_LAYER_SHIFT);
            r[i].flags = (uint16_t)f;
        }
        acc += (f & F_VISIBLE) ? (double)((f >> F_MAT_SHIFT) & F_MAT_MASK) : 0.0;
    }
    return acc;
}

NOINLINE double write_row_bit(void *vp, size_t n) {
    RowBitU *r = (RowBitU *)vp;
    for (size_t i = 0; i < n; i++) r[i].selected = 1;
    return 0.0;
}

NOINLINE double write_row_mask(void *vp, size_t n) {
    RowMask16 *r = (RowMask16 *)vp;
    for (size_t i = 0; i < n; i++) r[i].flags |= F_SELECTED;
    return 0.0;
}

NOINLINE double toggle_row_bit(void *vp, size_t n) {
    RowBitU *r = (RowBitU *)vp;
    for (size_t i = 0; i < n; i++) r[i].selected = !r[i].selected;
    return 0.0;
}

NOINLINE double toggle_row_mask(void *vp, size_t n) {
    RowMask16 *r = (RowMask16 *)vp;
    for (size_t i = 0; i < n; i++) r[i].flags ^= F_SELECTED;
    return 0.0;
}

/* ======================== COMPACT HOT ROW (8 bytes) ======================== */

NOINLINE double scan_hot_bit(void *vp, size_t n) {
    const HotBitU *r = (const HotBitU *)vp;
    double s = 0.0;
    for (size_t i = 0; i < n; i++) s += (double)r[i].material;
    return s;
}

NOINLINE double scan_hot_mask16(void *vp, size_t n) {
    const HotMask16 *r = (const HotMask16 *)vp;
    double s = 0.0;
    for (size_t i = 0; i < n; i++) s += (double)((r[i].flags >> F_MAT_SHIFT) & F_MAT_MASK);
    return s;
}

NOINLINE double scan_hot_mask32(void *vp, size_t n) {
    const HotMask32 *r = (const HotMask32 *)vp;
    double s = 0.0;
    for (size_t i = 0; i < n; i++) s += (double)((r[i].flags >> F_MAT_SHIFT) & F_MAT_MASK);
    return s;
}

NOINLINE double scan_hot_soa(void *vp, size_t n) {
    const HotSoA *s = (const HotSoA *)vp;
    double acc = 0.0;
    for (size_t i = 0; i < n; i++) acc += (double)((s->flags[i] >> F_MAT_SHIFT) & F_MAT_MASK);
    return acc;
}

NOINLINE double set_hot_bit(void *vp, size_t n) {
    HotBitU *r = (HotBitU *)vp;
    for (size_t i = 0; i < n; i++) r[i].selected = 1;
    return 0.0;
}

NOINLINE double set_hot_mask16(void *vp, size_t n) {
    HotMask16 *r = (HotMask16 *)vp;
    for (size_t i = 0; i < n; i++) r[i].flags |= F_SELECTED;
    return 0.0;
}

NOINLINE double set_hot_mask32(void *vp, size_t n) {
    HotMask32 *r = (HotMask32 *)vp;
    for (size_t i = 0; i < n; i++) r[i].flags |= F_SELECTED;
    return 0.0;
}

NOINLINE double toggle_hot_bit(void *vp, size_t n) {
    HotBitU *r = (HotBitU *)vp;
    for (size_t i = 0; i < n; i++) r[i].selected = !r[i].selected;
    return 0.0;
}

NOINLINE double toggle_hot_mask16(void *vp, size_t n) {
    HotMask16 *r = (HotMask16 *)vp;
    for (size_t i = 0; i < n; i++) r[i].flags ^= F_SELECTED;
    return 0.0;
}

NOINLINE double toggle_hot_mask32(void *vp, size_t n) {
    HotMask32 *r = (HotMask32 *)vp;
    for (size_t i = 0; i < n; i++) r[i].flags ^= F_SELECTED;
    return 0.0;
}

NOINLINE double read_hot_bit(void *vp, size_t n) {
    const HotBitU *r = (const HotBitU *)vp;
    double acc = 0.0;
    for (size_t i = 0; i < n; i++) {
        if (r[i].visible) acc += (double)r[i].id;
        acc += (double)(r[i].layer + r[i].material);
    }
    return acc;
}

NOINLINE double read_hot_mask16(void *vp, size_t n) {
    const HotMask16 *r = (const HotMask16 *)vp;
    double acc = 0.0;
    for (size_t i = 0; i < n; i++) {
        uint32_t f = r[i].flags;
        if (f & F_VISIBLE) acc += (double)r[i].id;
        acc += (double)(((f >> F_LAYER_SHIFT) & F_LAYER_MASK) +
                        ((f >> F_MAT_SHIFT) & F_MAT_MASK));
    }
    return acc;
}

/* ======================== 8-BIT FLAGS ======================== */

NOINLINE double read_bit8(void *vp, size_t n) {
    const HotBit8 *r = (const HotBit8 *)vp;
    double acc = 0.0;
    for (size_t i = 0; i < n; i++) {
        if (r[i].visible) acc += (double)r[i].id;
        acc += (double)r[i].layer;
    }
    return acc;
}

NOINLINE double read_mask8(void *vp, size_t n) {
    const HotMask8 *r = (const HotMask8 *)vp;
    double acc = 0.0;
    for (size_t i = 0; i < n; i++) {
        uint32_t f = r[i].flags;
        if (f & F_VISIBLE) acc += (double)r[i].id;
        acc += (double)((f >> F_LAYER_SHIFT) & F_LAYER_MASK);
    }
    return acc;
}

NOINLINE double set_bit8(void *vp, size_t n) {
    HotBit8 *r = (HotBit8 *)vp;
    for (size_t i = 0; i < n; i++) r[i].selected = 1;
    return 0.0;
}

NOINLINE double set_mask8(void *vp, size_t n) {
    HotMask8 *r = (HotMask8 *)vp;
    for (size_t i = 0; i < n; i++) r[i].flags |= F_SELECTED;
    return 0.0;
}

/* ======================== HARNESS ======================== */

static double now_s(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC_RAW, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static int cmp_double(const void *a, const void *b) {
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

static double *g_t;
static int g_reps;

static double bench_one(const char *group, const char *name,
                        double (*fn)(void *, size_t), void *data, size_t n) {
    for (int w = 0; w < 4; w++) (void)fn(data, n); /* warmup */
    double check = 0.0;
    for (int i = 0; i < g_reps; i++) {
        double t0 = now_s();
        check = fn(data, n);
        double t1 = now_s();
        g_t[i] = (t1 - t0) * 1e9 / (double)n;
    }
    qsort(g_t, (size_t)g_reps, sizeof(double), cmp_double);
    double med = g_t[g_reps / 2];
    double p95 = g_t[(int)((double)(g_reps - 1) * 0.95)];
    printf("  %-10s %-10s median %8.3f  p95 %8.3f  min %8.3f ns/row   check %.0f\n",
           group, name, med, p95, g_t[0], check);
    return med;
}

int main(int argc, char **argv) {
    size_t n = (argc > 1) ? strtoull(argv[1], NULL, 0) : (1u << 18);
    g_reps = (argc > 2) ? atoi(argv[2]) : 31;

    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(0, &set);
    sched_setaffinity(0, sizeof(set), &set);

    printf("N=%zu rows  reps=%d\n", n, g_reps);
    printf("layout: RowBitU=%zu RowBitUS=%zu RowMask16=%zu | HotBitU=%zu HotMask16=%zu HotMask32=%zu | HotBit8=%zu HotMask8=%zu\n",
           sizeof(RowBitU), sizeof(RowBitUS), sizeof(RowMask16),
           sizeof(HotBitU), sizeof(HotMask16), sizeof(HotMask32),
           sizeof(HotBit8), sizeof(HotMask8));

    size_t row_bytes = ((n * sizeof(RowMask16)) + 63u) & ~(size_t)63u;
    size_t hot_bytes = ((n * sizeof(HotMask32)) + 63u) & ~(size_t)63u;
    size_t soa_bytes = ((n * sizeof(uint16_t)) + 63u) & ~(size_t)63u;

    RowBitU *row_bit = NULL; RowBitUS *row_bits = NULL; RowMask16 *row_mask = NULL;
    HotBitU *hot_bit = NULL; HotMask16 *hot_mask16 = NULL; HotMask32 *hot_mask32 = NULL;
    HotBit8 *hot_bit8 = NULL; HotMask8 *hot_mask8 = NULL;
    RowSoA row_soa = {0};
    HotSoA hot_soa = {0};

    if (posix_memalign((void **)&row_bit, 64, row_bytes) ||
        posix_memalign((void **)&row_bits, 64, row_bytes) ||
        posix_memalign((void **)&row_mask, 64, row_bytes) ||
        posix_memalign((void **)&hot_bit, 64, hot_bytes) ||
        posix_memalign((void **)&hot_mask16, 64, hot_bytes) ||
        posix_memalign((void **)&hot_mask32, 64, hot_bytes) ||
        posix_memalign((void **)&hot_bit8, 64, hot_bytes) ||
        posix_memalign((void **)&hot_mask8, 64, hot_bytes) ||
        posix_memalign((void **)&row_soa.x, 64, n * sizeof(float)) ||
        posix_memalign((void **)&row_soa.y, 64, n * sizeof(float)) ||
        posix_memalign((void **)&row_soa.z, 64, n * sizeof(float)) ||
        posix_memalign((void **)&row_soa.flags, 64, soa_bytes) ||
        posix_memalign((void **)&hot_soa.ids, 64, n * sizeof(uint32_t)) ||
        posix_memalign((void **)&hot_soa.flags, 64, soa_bytes)) return 1;

    memset(row_bit, 0, row_bytes); memset(row_bits, 0, row_bytes); memset(row_mask, 0, row_bytes);
    memset(hot_bit, 0, hot_bytes); memset(hot_mask16, 0, hot_bytes); memset(hot_mask32, 0, hot_bytes);
    memset(hot_bit8, 0, hot_bytes); memset(hot_mask8, 0, hot_bytes);

    for (size_t i = 0; i < n; i++) {
        unsigned alive = (i % 3) == 0;
        unsigned visible = (i % 5) != 0;
        unsigned selected = (i % 7) == 0;
        unsigned dynamic = (i % 2) == 0;
        unsigned layer = (unsigned)(i & 15);
        unsigned material = (unsigned)((i * 37u) & 255u);
        uint16_t f = pack_flags(alive, visible, selected, dynamic, layer, material);
        uint8_t f8 = pack_flags8(alive, visible, selected, dynamic, layer);
        float x = (float)((int)(i & 1023) - 512) * 0.01f;
        float y = (float)(int)(i & 255) * 0.02f;
        float z = (float)(int)(i & 63) * 0.03f;

        row_bit[i].id = row_bits[i].id = row_mask[i].id = (uint32_t)i;
        row_bit[i].x = row_bits[i].x = row_mask[i].x = x;
        row_bit[i].y = row_bits[i].y = row_mask[i].y = y;
        row_bit[i].z = row_bits[i].z = row_mask[i].z = z;
        row_bit[i].alive = row_bits[i].alive = alive;
        row_bit[i].visible = row_bits[i].visible = visible;
        row_bit[i].selected = row_bits[i].selected = selected;
        row_bit[i].dynamic = row_bits[i].dynamic = dynamic;
        row_bit[i].layer = row_bits[i].layer = layer;
        row_bit[i].material = row_bits[i].material = material;
        row_mask[i].flags = f;

        row_soa.x[i] = x; row_soa.y[i] = y; row_soa.z[i] = z; row_soa.flags[i] = f;

        hot_bit[i].id = hot_mask16[i].id = hot_mask32[i].id = (uint32_t)i;
        hot_bit[i].alive = alive; hot_bit[i].visible = visible;
        hot_bit[i].selected = selected; hot_bit[i].dynamic = dynamic;
        hot_bit[i].layer = layer; hot_bit[i].material = material;
        hot_mask16[i].flags = f; hot_mask32[i].flags = f;

        hot_soa.ids[i] = (uint32_t)i; hot_soa.flags[i] = f;

        hot_bit8[i].id = hot_mask8[i].id = (uint32_t)i;
        hot_bit8[i].alive = alive; hot_bit8[i].visible = visible;
        hot_bit8[i].selected = selected; hot_bit8[i].dynamic = dynamic;
        hot_bit8[i].layer = layer;
        hot_mask8[i].flags = f8;
    }

    g_t = (double *)malloc((size_t)g_reps * sizeof(double));

    printf("\n-- wide 20-byte rows: read (branchy mix) --\n");
    bench_one("row-read", "bitfield", read_row_bit, row_bit, n);
    bench_one("row-read", "mask16", read_row_mask, row_mask, n);
    bench_one("row-read", "soa16", read_row_soa, &row_soa, n);

    printf("\n-- wide 20-byte rows: mutate (RMW toggle + bump layer) --\n");
    bench_one("row-mut", "bitfield", mutate_row_bit, row_bit, n);
    bench_one("row-mut", "mask16", mutate_row_mask, row_mask, n);

    printf("\n-- wide 20-byte rows: set selected bit --\n");
    bench_one("row-set", "bitfield", write_row_bit, row_bit, n);
    bench_one("row-set", "mask16", write_row_mask, row_mask, n);

    printf("\n-- wide 20-byte rows: toggle selected bit --\n");
    bench_one("row-tog", "bitfield", toggle_row_bit, row_bit, n);
    bench_one("row-tog", "mask16", toggle_row_mask, row_mask, n);

    printf("\n-- compact 8-byte rows: sum material field --\n");
    bench_one("hot-scan", "bitfield", scan_hot_bit, hot_bit, n);
    bench_one("hot-scan", "mask16", scan_hot_mask16, hot_mask16, n);
    bench_one("hot-scan", "mask32", scan_hot_mask32, hot_mask32, n);
    bench_one("hot-scan", "soa16", scan_hot_soa, &hot_soa, n);

    printf("\n-- compact 8-byte rows: set selected bit --\n");
    bench_one("hot-set", "bitfield", set_hot_bit, hot_bit, n);
    bench_one("hot-set", "mask16", set_hot_mask16, hot_mask16, n);
    bench_one("hot-set", "mask32", set_hot_mask32, hot_mask32, n);

    printf("\n-- compact 8-byte rows: toggle selected bit --\n");
    bench_one("hot-tog", "bitfield", toggle_hot_bit, hot_bit, n);
    bench_one("hot-tog", "mask16", toggle_hot_mask16, hot_mask16, n);
    bench_one("hot-tog", "mask32", toggle_hot_mask32, hot_mask32, n);

    printf("\n-- compact 8-byte rows: read (visible + fields) --\n");
    bench_one("hot-read", "bitfield", read_hot_bit, hot_bit, n);
    bench_one("hot-read", "mask16", read_hot_mask16, hot_mask16, n);

    printf("\n-- 8-bit flag rows: read / set --\n");
    bench_one("bit8-read", "bitfield", read_bit8, hot_bit8, n);
    bench_one("bit8-read", "mask8", read_mask8, hot_mask8, n);
    bench_one("bit8-set", "bitfield", set_bit8, hot_bit8, n);
    bench_one("bit8-set", "mask8", set_mask8, hot_mask8, n);

    free(g_t);
    free(row_bit); free(row_bits); free(row_mask);
    free(hot_bit); free(hot_mask16); free(hot_mask32);
    free(hot_bit8); free(hot_mask8);
    free(row_soa.x); free(row_soa.y); free(row_soa.z); free(row_soa.flags);
    free(hot_soa.ids); free(hot_soa.flags);
    return 0;
}
