#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <math.h>

#include "mu.h"
#include "mu/mu_ecs.h"
#include "mu/mu_mmap_store.h"
#include "mu/mu_parallel_scan.h"
#include "mu/mu_mpmc_queue.h"
#include "mu/mu_perfect_hash.h"
#include "mu/mu_intern.h"
#include "mu/mu_id_alloc.h"
#include "mu/mu_kdtree.h"
#include "mu/mu_profile.h"
#include "mu/mu_sorted_map.h"
#include "mu/mu_thread_system.h"
#include "mu/mu_csr.h"
#include "mu/mu_bitserial.h"

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(cond, msg)                                                        \
    do {                                                                        \
        if (cond) {                                                             \
            ++g_pass;                                                           \
        } else {                                                                \
            ++g_fail;                                                           \
            fprintf(stderr, "[FAIL] %s (line %d)\n", (msg), __LINE__);          \
        }                                                                       \
    } while (0)

static uint64_t splitmix(uint64_t* s)
{
    uint64_t z = (*s += UINT64_C(0x9E3779B97F4A7C15));
    z = (z ^ (z >> 30)) * UINT64_C(0xBF58476D1CE4E5B9);
    z = (z ^ (z >> 27)) * UINT64_C(0x94D049BB133111EB);
    return z ^ (z >> 31);
}

static int cmp_u32(const void* a, const void* b)
{
    uint32_t x = *(const uint32_t*)a, y = *(const uint32_t*)b;
    return (x > y) - (x < y);
}

static int cmp_i32(const void* a, const void* b)
{
    int32_t x = *(const int32_t*)a, y = *(const int32_t*)b;
    return (x > y) - (x < y);
}

static int cmp_i64(const void* a, const void* b)
{
    int64_t x = *(const int64_t*)a, y = *(const int64_t*)b;
    return (x > y) - (x < y);
}

static int cmp_f64(const void* a, const void* b)
{
    double x = *(const double*)a, y = *(const double*)b;
    return (x > y) - (x < y);
}

/* =========================================================================
 * Phase 3: Swiss Set, Multi-width Radix Sort, Typed SIMD, B+ Tree,
 *          Stable Vec, Handle Pool, Columnar Table, MMap, PScan, MPMC,
 *          Bip Buffer, Sparse/Archetype ECS
 * ========================================================================= */

static void test_swiss_set(void)
{
    mu_swiss_set s;
    CHECK(mu_swiss_set_init(&s, 32u), "swiss_set init");
    CHECK(((uintptr_t)s.ctrl & 63u) == 0u, "swiss_set ctrl 64B aligned");

    CHECK(mu_swiss_set_insert(&s, 0ull), "swiss_set insert 0");
    CHECK(mu_swiss_set_insert(&s, UINT64_MAX), "swiss_set insert UINT64_MAX");
    bool ins_dup = true;
    CHECK(mu_swiss_set_insert_ex(&s, 0ull, &ins_dup) && !ins_dup,
          "swiss_set dup insert sets out_inserted=false");
    CHECK(mu_swiss_set_contains(&s, 0ull), "swiss_set contains 0");
    CHECK(mu_swiss_set_contains(&s, UINT64_MAX), "swiss_set contains UINT64_MAX");

    bool ok = false;
    for (uint64_t i = 1u; i < 4000u; ++i)
        CHECK(mu_swiss_set_insert_ex(&s, i * 17ull, &ok) && ok, "swiss_set grow");
    for (uint64_t i = 1u; i < 4000u; i += 2u)
        CHECK(mu_swiss_set_remove(&s, i * 17ull), "swiss_set remove odd");
    for (uint64_t i = 1u; i < 4000u; ++i)
        CHECK(mu_swiss_set_contains(&s, i * 17ull) == ((i % 2u) == 0u),
              "swiss_set odd removed / even kept");
    mu_swiss_set_destroy(&s);

    uint8_t      st_ctrl[64 + 16];
    uint64_t     st_keys[64];
    mu_swiss_set ss;
    CHECK(mu_swiss_set_init_static(&ss, st_ctrl, st_keys, 64u), "swiss_set static");
    for (uint64_t i = 0u; i < 50u; ++i)
        CHECK(mu_swiss_set_insert(&ss, i + 100u), "swiss_set static insert");
    CHECK(mu_swiss_set_contains(&ss, 149u), "swiss_set static lookup");
    mu_swiss_set_clear(&ss);
    CHECK(ss.count == 0u && !mu_swiss_set_contains(&ss, 149u), "swiss_set clear");
}

static void test_sort_phase3(void)
{
    const uint32_t n = 45000u;
    uint32_t* ukeys = (uint32_t*)malloc(n * sizeof(uint32_t));
    uint32_t* upay  = (uint32_t*)malloc(n * sizeof(uint32_t));
    uint32_t* uref  = (uint32_t*)malloc(n * sizeof(uint32_t));
    uint64_t  seed  = 123456789ull;
    for (uint32_t i = 0u; i < n; ++i) {
        uint32_t v = (uint32_t)splitmix(&seed);
        ukeys[i]   = v;
        uref[i]    = v;
        upay[i]    = v ^ 0xA5A5A5A5u;
    }
    CHECK(mu_radix_sort_u32(ukeys, upay, n), "radix u32 11/11/10 with payload");
    qsort(uref, n, sizeof(uint32_t), cmp_u32);
    bool match = true;
    for (uint32_t i = 0u; i < n; ++i) {
        if (ukeys[i] != uref[i] || upay[i] != (ukeys[i] ^ 0xA5A5A5A5u)) {
            match = false;
            break;
        }
    }
    CHECK(match, "radix u32 exact order + payload");

    int32_t*  ikeys = (int32_t*)malloc(n * sizeof(int32_t));
    int32_t*  iref  = (int32_t*)malloc(n * sizeof(int32_t));
    uint32_t* ipay  = (uint32_t*)malloc(n * sizeof(uint32_t));
    for (uint32_t i = 0u; i < n; ++i) {
        int32_t v = (int32_t)splitmix(&seed);
        if (i == 0u) v = INT32_MIN;
        if (i == 1u) v = INT32_MAX;
        if (i == 2u) v = -1;
        if (i == 3u) v = 0;
        ikeys[i] = iref[i] = v;
        ipay[i]  = (uint32_t)v ^ 0x55555555u;
    }
    CHECK(mu_radix_sort_i32(ikeys, ipay, n), "radix i32");
    qsort(iref, n, sizeof(int32_t), cmp_i32);
    match = true;
    for (uint32_t i = 0u; i < n; ++i) {
        if (ikeys[i] != iref[i] || ipay[i] != ((uint32_t)ikeys[i] ^ 0x55555555u)) {
            match = false;
            break;
        }
    }
    CHECK(match, "radix i32 exact order + payload");

    int64_t*  lkeys = (int64_t*)malloc(n * sizeof(int64_t));
    int64_t*  lref  = (int64_t*)malloc(n * sizeof(int64_t));
    uint32_t* lpay  = (uint32_t*)malloc(n * sizeof(uint32_t));
    for (uint32_t i = 0u; i < n; ++i) {
        int64_t v = (int64_t)splitmix(&seed);
        if (i == 0u) v = INT64_MIN;
        if (i == 1u) v = INT64_MAX;
        if (i == 2u) v = -1;
        lkeys[i] = lref[i] = v;
        lpay[i]  = (uint32_t)(v & 0xFFFFFFFFu);
    }
    CHECK(mu_radix_sort_i64(lkeys, lpay, n), "radix i64");
    qsort(lref, n, sizeof(int64_t), cmp_i64);
    match = true;
    for (uint32_t i = 0u; i < n; ++i) {
        if (lkeys[i] != lref[i] || lpay[i] != (uint32_t)(lkeys[i] & 0xFFFFFFFFu)) {
            match = false;
            break;
        }
    }
    CHECK(match, "radix i64 exact order + payload");

    double*   dkeys = (double*)malloc(n * sizeof(double));
    double*   dref  = (double*)malloc(n * sizeof(double));
    uint32_t* dpay  = (uint32_t*)malloc(n * sizeof(uint32_t));
    for (uint32_t i = 0u; i < n; ++i) {
        double v = ((double)(int64_t)splitmix(&seed)) / 1e12;
        if (i == 0u) v = -INFINITY;
        if (i == 1u) v = INFINITY;
        if (i == 2u) v = -0.0;
        if (i == 3u) v = 0.0;
        dkeys[i] = dref[i] = v;
        dpay[i]  = (v < 0.0) ? 1u : 2u;
    }
    CHECK(mu_radix_sort_f64(dkeys, dpay, n), "radix f64");
    qsort(dref, n, sizeof(double), cmp_f64);
    match = true;
    for (uint32_t i = 0u; i < n; ++i) {
        if (dkeys[i] != dref[i]) {
            match = false;
            break;
        }
    }
    CHECK(match, "radix f64 exact order");

    free(ukeys); free(upay); free(uref);
    free(ikeys); free(iref); free(ipay);
    free(lkeys); free(lref); free(lpay);
    free(dkeys); free(dref); free(dpay);
}

static void test_simd_phase3(void)
{
    int32_t a4[4] = { 1, -2, 30, 4 };
    int32_t b4[4] = { 9,  2, 30, -4 };
    int32_t o4[4];
    mu_i32x4 va = mu_i32x4_load(a4);
    mu_i32x4 vb = mu_i32x4_load(b4);
    mu_i32x4_store(o4, mu_i32x4_mul(mu_i32x4_add(va, vb), mu_i32x4_sub(va, vb)));
    for (int i = 0; i < 4; ++i)
        CHECK(o4[i] == (a4[i] + b4[i]) * (a4[i] - b4[i]), "mu_i32x4 arith");
    CHECK(mu_i32x4_movemask(mu_i32x4_cmpeq(va, vb)) == (1 << 2),
          "mu_i32x4 cmpeq movemask");

    int32_t a8[8] = { 5, 10, -3, 7, 8, 9, 100, -50 };
    int32_t b8[8] = { 5,  2, -3, 1, 8, 0,  99, -50 };
    int32_t o8[8];
    mu_i32x8 v8a = mu_i32x8_load(a8);
    mu_i32x8 v8b = mu_i32x8_load(b8);
    mu_i32x8_store(o8, mu_i32x8_add(v8a, v8b));
    for (int i = 0; i < 8; ++i)
        CHECK(o8[i] == a8[i] + b8[i], "mu_i32x8 add");
    CHECK(mu_i32x8_movemask(mu_i32x8_cmpeq(v8a, v8b)) ==
              ((1 << 0) | (1 << 2) | (1 << 4) | (1 << 7)),
          "mu_i32x8 cmpeq movemask");

    float  fa[137], fb[137];
    double ref_sum = 0.0, ref_dot = 0.0, ref_l2 = 0.0;
    float  ref_min = 1e30f, ref_max = -1e30f;
    uint32_t ref_idx[137], simd_idx[137], ref_cnt = 0u;
    for (uint32_t i = 0u; i < 137u; ++i) {
        fa[i] = (float)((int32_t)i - 50) * 0.5f;
        fb[i] = (float)(137u - i) * 0.25f;
        ref_sum += fa[i];
        ref_dot += (double)fa[i] * fb[i];
        double d = (double)fa[i] - (double)fb[i];
        ref_l2  += d * d;
        if (fa[i] < ref_min) ref_min = fa[i];
        if (fa[i] > ref_max) ref_max = fa[i];
        if (fa[i] > 2.0f) ref_idx[ref_cnt++] = i;
    }
    CHECK(fabsf(mu_simd_sum_f32(fa, 137u) - (float)ref_sum) < 1e-2f, "mu_simd_sum_f32");
    CHECK(fabsf(mu_simd_dot_f32(fa, fb, 137u) - (float)ref_dot) < 1e-1f, "mu_simd_dot_f32");
    CHECK(fabsf(mu_simd_l2_sq_f32(fa, fb, 137u) - (float)ref_l2) < 1e-1f, "mu_simd_l2_sq_f32");
    float mn = 0.0f, mx = 0.0f;
    mu_simd_minmax_f32(fa, 137u, &mn, &mx);
    CHECK(mn == ref_min && mx == ref_max, "mu_simd_minmax_f32");
    uint32_t sc = mu_simd_filter_gt_f32(fa, 137u, 2.0f, simd_idx, 137u);
    CHECK(sc == ref_cnt && memcmp(ref_idx, simd_idx, ref_cnt * sizeof(uint32_t)) == 0,
          "mu_simd_filter_gt_f32");

    uint32_t pin[131], pout[131], pinplace[131];
    for (uint32_t i = 0u; i < 131u; ++i) {
        pin[i] = (i % 7u) + 1u;
        pinplace[i] = pin[i];
    }
    uint32_t tot_inc = mu_simd_prefix_sum_u32(pin, pout, 131u, true);
    uint32_t tot_exc = mu_simd_prefix_sum_u32(pinplace, pinplace, 131u, false);
    uint32_t run = 0u;
    bool ok_inc = true, ok_exc = true;
    for (uint32_t i = 0u; i < 131u; ++i) {
        if (pinplace[i] != run) ok_exc = false;
        run += pin[i];
        if (pout[i] != run) ok_inc = false;
    }
    CHECK(ok_inc && tot_inc == run, "mu_simd_prefix_sum_u32 inc");
    CHECK(ok_exc && tot_exc == run, "mu_simd_prefix_sum_u32 exc in-place");
}

static uint64_t g_bp_sum = 0;
static uint32_t g_bp_cnt = 0;
static bool bp_visit(uint64_t k, uint64_t v, void* user)
{
    (void)user;
    g_bp_sum += k + v;
    ++g_bp_cnt;
    return true;
}

static void test_bplus_tree(void)
{
    mu_bplus_tree t;
    CHECK(mu_bplus_tree_init(&t), "bplus init");

    enum { KMAX = 256 };
    uint8_t  present[KMAX];
    uint64_t oracle_vals[KMAX];
    memset(present, 0, sizeof(present));
    memset(oracle_vals, 0, sizeof(oracle_vals));

    uint64_t rng          = 987654321ull;
    uint32_t expected_cnt = 0u;
    for (uint32_t step = 0u; step < 5000u; ++step) {
        uint64_t k  = splitmix(&rng) % KMAX;
        uint32_t op = (uint32_t)(splitmix(&rng) % 10u);
        if (op < 5u) {
            uint64_t val = splitmix(&rng);
            bool ok = false, ins = mu_bplus_tree_insert_ex(&t, k, val, NULL, &ok);
            CHECK(ok, "bplus insert ok");
            if (!present[k]) {
                CHECK(ins, "bplus new insert flag");
                present[k] = 1u;
                ++expected_cnt;
            } else {
                CHECK(!ins, "bplus overwrite insert flag");
            }
            oracle_vals[k] = val;
        } else if (op < 8u) {
            uint64_t remv = 0;
            bool got = mu_bplus_tree_remove(&t, k, &remv);
            if (present[k]) {
                CHECK(got && remv == oracle_vals[k], "bplus remove match");
                present[k] = 0u;
                --expected_cnt;
            } else {
                CHECK(!got, "bplus remove missing");
            }
        } else {
            uint64_t gv = 0;
            bool found = mu_bplus_tree_get(&t, k, &gv);
            CHECK(found == (present[k] != 0u), "bplus get presence");
            if (found) CHECK(gv == oracle_vals[k], "bplus get value");
        }
        if ((step % 500u) == 499u) {
            CHECK(mu_bplus_tree_count(&t) == expected_cnt, "bplus exact count");
            g_bp_sum = 0;
            g_bp_cnt = 0;
            mu_bplus_tree_range_for_each(&t, 0, KMAX - 1, bp_visit, NULL);
            uint64_t osum = 0;
            uint32_t ocnt = 0;
            for (uint32_t i = 0; i < KMAX; ++i) {
                if (present[i]) {
                    osum += i + oracle_vals[i];
                    ++ocnt;
                }
            }
            CHECK(g_bp_cnt == ocnt && g_bp_sum == osum, "bplus leaf-chain parity");
        }
    }

    for (uint32_t i = 0; i < KMAX; ++i) {
        if (present[i]) CHECK(mu_bplus_tree_remove(&t, i, NULL), "bplus drain");
    }
    CHECK(mu_bplus_tree_count(&t) == 0u && t.height == 1u, "bplus collapsed empty");
    mu_bplus_tree_destroy(&t);
}

static uint32_t g_sv_chunks_sum = 0u;
static void sv_visit(void* ptr, uint32_t cnt, void* user)
{
    (void)ptr;
    (void)user;
    g_sv_chunks_sum += cnt;
}

static void test_stable_vec_and_handles_and_columnar(void)
{
    mu_stable_vec sv;
    CHECK(mu_stable_vec_init(&sv, sizeof(uint64_t), 64u), "stable_vec init");
    uint64_t* saved_ptrs[5];
    uint32_t  watch[5] = { 0u, 63u, 64u, 191u, 5000u };
    uint32_t  wi       = 0u;
    for (uint32_t i = 0u; i < 10000u; ++i) {
        uint64_t  val = (uint64_t)i * 131u + 7ull;
        uint64_t* p   = (uint64_t*)mu_stable_vec_push(&sv, &val);
        CHECK(p != NULL, "stable_vec push");
        if (wi < 5u && i == watch[wi]) saved_ptrs[wi++] = p;
    }
    for (uint32_t k = 0u; k < 5u; ++k) {
        CHECK(*saved_ptrs[k] == (uint64_t)watch[k] * 131u + 7ull,
              "stable_vec pointer never moved");
        CHECK(saved_ptrs[k] == (uint64_t*)mu_stable_vec_at(&sv, watch[k]),
              "stable_vec at matches");
    }
    g_sv_chunks_sum = 0u;
    mu_stable_vec_for_each_chunk(&sv, sv_visit, NULL);
    CHECK(g_sv_chunks_sum == 10000u, "stable_vec for_each_chunk sum");
    mu_stable_vec_destroy(&sv);

    mu_handle_pool hp;
    CHECK(mu_handle_pool_init(&hp, sizeof(uint64_t), 64u), "handle_pool init");
    mu_handle_t hs[64];
    for (uint32_t i = 0u; i < 64u; ++i) {
        uint64_t v = i + 1000ull;
        hs[i]      = mu_handle_pool_alloc(&hp, &v);
        CHECK(mu_handle_pool_valid(&hp, hs[i]), "handle valid");
    }
    CHECK(mu_handle_pool_free(&hp, hs[3]), "handle free 3");
    CHECK(!mu_handle_pool_valid(&hp, hs[3]), "stale handle 3 rejected");
    CHECK(mu_handle_pool_get(&hp, hs[3]) == NULL, "stale get NULL");
    CHECK(*(uint64_t*)mu_handle_pool_get(&hp, hs[63]) == 1063ull,
          "moved tail accessible via handle");

    for (uint32_t i = 0u; i < 64u; ++i) {
        if (i != 3u) mu_handle_pool_free(&hp, hs[i]);
    }
    CHECK(mu_handle_pool_count(&hp) == 0u, "handle_pool empty");
    mu_handle_t rec = mu_handle_pool_alloc(&hp, NULL);
    CHECK(mu_handle_index(rec) == 3u && mu_handle_gen(rec) == 2u,
          "handle_pool FIFO quarantine");
    CHECK(!mu_handle_pool_valid(&hp, hs[3]), "old gen1 rejected");
    mu_handle_pool_destroy(&hp);

    mu_col_desc cols[3] = {
        { sizeof(uint32_t), "id" },
        { sizeof(float), "score" },
        { sizeof(uint64_t), "tag" }
    };
    mu_col_table tbl;
    CHECK(mu_col_table_init(&tbl, cols, 3u, 32u), "col_table init");
    CHECK((((uintptr_t)mu_col_table_col(&tbl, 0) & 63u) == 0u) &&
              (((uintptr_t)mu_col_table_col(&tbl, 1) & 63u) == 0u) &&
              (((uintptr_t)mu_col_table_col(&tbl, 2) & 63u) == 0u),
          "col_table 64B align");
    uint32_t b_ids[200];
    float    b_sc[200];
    uint64_t b_tg[200];
    for (uint32_t i = 0u; i < 200u; ++i) {
        b_ids[i] = i;
        b_sc[i]  = (float)i * 0.5f;
        b_tg[i]  = (uint64_t)i * 3ull;
    }
    const void* batch[3] = { b_ids, b_sc, b_tg };
    CHECK(mu_col_table_push_batch(&tbl, batch, 200u), "col_table push_batch");
    CHECK(fabsf(mu_col_table_sum_f32(&tbl, 1u) - 9950.0f) < 1e-1f, "col_table sum_f32");
    uint32_t hit_rows[64];
    CHECK(mu_col_table_filter_u32_range(&tbl, 0u, 10u, 19u, hit_rows, 64u) == 10u,
          "col_table filter_u32");
    CHECK(mu_col_table_swap_remove(&tbl, 5u), "col_table swap_remove");
    CHECK(mu_col_table_count(&tbl) == 199u &&
              ((uint32_t*)mu_col_table_col(&tbl, 0u))[5] == 199u,
          "col_table swap-moved last row");
    mu_col_table_destroy(&tbl);
}

static void test_mmap_and_pscan_and_mpmc(void)
{
    const char* path = "/tmp/mu_dod_mmap_gate.bin";
    remove(path);

    mu_mmap_store ms;
    CHECK(mu_mmap_store_open(&ms, path, MU_MMAP_READ_WRITE, 4096u), "mmap open rw");
    uint32_t* pay = (uint32_t*)mu_mmap_store_payload_mut(&ms, sizeof(mu_mmap_header));
    for (uint32_t i = 0u; i < 256u; ++i) pay[i] = i * 7u + 3u;
    CHECK(mu_mmap_store_write_header(&ms, 0x4D554442u, 1u, 256u * sizeof(uint32_t), 256u),
          "mmap write header");
    CHECK(mu_mmap_store_flush(&ms, 0u, 0u, true), "mmap flush sync");
    CHECK(mu_mmap_store_resize(&ms, 8192u) && ms.size == 8192u, "mmap resize");
    mu_mmap_store_close(&ms);

    CHECK(mu_mmap_store_open(&ms, path, MU_MMAP_READ_ONLY, 0u), "mmap open ro");
    CHECK(mu_mmap_store_advise(&ms, 0u, 0u, MU_MMAP_HINT_SEQUENTIAL), "mmap advise");
    mu_mmap_header hdr;
    CHECK(mu_mmap_store_validate_header(&ms, 0x4D554442u, 1u, true, &hdr),
          "mmap validate checksum");
    const uint32_t* rpay =
        (const uint32_t*)mu_mmap_store_payload_const(&ms, sizeof(mu_mmap_header));
    CHECK(rpay[255] == 255u * 7u + 3u && hdr.record_count == 256u, "mmap ro payload");
    mu_mmap_store_close(&ms);

    CHECK(mu_mmap_store_open(&ms, path, MU_MMAP_COPY_ON_WRITE, 0u), "mmap open cow");
    ((uint8_t*)ms.data)[sizeof(mu_mmap_header) + 12u] ^= 0xFFu;
    CHECK(!mu_mmap_store_validate_header(&ms, 0x4D554442u, 1u, true, NULL),
          "mmap checksum catches corruption");
    mu_mmap_store_close(&ms);
    CHECK(mu_mmap_store_open(&ms, path, MU_MMAP_READ_ONLY, 0u), "mmap cow left file untouched");
    CHECK(mu_mmap_store_validate_header(&ms, 0x4D554442u, 1u, true, NULL),
          "mmap disk checksum intact");
    mu_mmap_store_close(&ms);
    remove(path);

    mu_task_scheduler* sched = NULL;
    mu_sched_init_desc sdesc = MU_SCHED_INIT_DESC_DEFAULT;
    sdesc.worker_count       = 4u;
    CHECK(mu_sched_init(&sched, &sdesc), "sched init 4 workers");
    const uint32_t pn  = 120000u;
    uint32_t*      psrc = (uint32_t*)malloc(pn * sizeof(uint32_t));
    uint32_t*      pdst = (uint32_t*)malloc(pn * sizeof(uint32_t));
    uint64_t*      u64s = (uint64_t*)malloc(pn * sizeof(uint64_t));
    float*         f32s = (float*)malloc(pn * sizeof(float));
    for (uint32_t i = 0u; i < pn; ++i) {
        psrc[i] = (i % 5u) + 1u;
        u64s[i] = (uint64_t)(i % 11u) + 1ull;
        f32s[i] = 1.0f;
    }
    mu_pscan_inclusive_u32(sched, psrc, pdst, pn);
    uint32_t acc = 0u;
    bool ok_pinc = true;
    for (uint32_t i = 0u; i < pn; ++i) {
        acc += psrc[i];
        if (pdst[i] != acc) {
            ok_pinc = false;
            break;
        }
    }
    CHECK(ok_pinc, "pscan inclusive u32");

    uint32_t* p_inp = (uint32_t*)malloc(pn * sizeof(uint32_t));
    memcpy(p_inp, psrc, pn * sizeof(uint32_t));
    uint32_t tot_exc = mu_pscan_exclusive_u32(sched, p_inp, p_inp, pn);
    acc = 0u;
    bool ok_pexc = (tot_exc > 0u);
    for (uint32_t i = 0u; i < pn; ++i) {
        if (p_inp[i] != acc) {
            ok_pexc = false;
            break;
        }
        acc += psrc[i];
    }
    CHECK(ok_pexc && tot_exc == acc, "pscan exclusive u32 in-place");

    uint64_t tot64 = mu_pscan_exclusive_u64(sched, u64s, u64s, pn);
    uint64_t acc64 = 0ull;
    bool ok64 = true;
    for (uint32_t i = 0u; i < pn; ++i) {
        if (u64s[i] != acc64) {
            ok64 = false;
            break;
        }
        acc64 += (uint64_t)(i % 11u) + 1ull;
    }
    CHECK(ok64 && tot64 == acc64, "pscan exclusive u64 in-place");

    mu_pscan_inclusive_f32(sched, f32s, f32s, pn);
    CHECK(fabsf(f32s[pn - 1u] - (float)pn) < 1.0f, "pscan inclusive f32");
    mu_sched_exit(&sched);
    free(psrc); free(pdst); free(p_inp); free(u64s); free(f32s);

    mu_bip_buffer bip;
    CHECK(mu_bip_buffer_init(&bip, 256u), "bip_buffer init");
    uint32_t wseq = 0u, rseq = 0u;
    for (uint32_t iter = 0u; iter < 4000u; ++iter) {
        uint32_t chunk = (iter % 29u) + 4u;
        uint8_t* w     = mu_bip_buffer_reserve(&bip, chunk);
        if (w) {
            for (uint32_t k = 0u; k < chunk; ++k) w[k] = (uint8_t)((wseq + k) & 0xFFu);
            wseq += chunk;
            CHECK(mu_bip_buffer_commit(&bip, chunk), "bip commit");
        }
        uint32_t avail = 0u;
        const uint8_t* r = mu_bip_buffer_peek(&bip, &avail);
        if (r && avail > 0u) {
            uint32_t take = (avail > 19u && (iter & 1u)) ? 19u : avail;
            for (uint32_t k = 0u; k < take; ++k) {
                if (r[k] != (uint8_t)((rseq + k) & 0xFFu)) {
                    CHECK(false, "bip stream corruption");
                    mu_bip_buffer_destroy(&bip);
                    return;
                }
            }
            rseq += take;
            CHECK(mu_bip_buffer_consume(&bip, take), "bip consume");
        }
    }
    uint32_t rem = 0u;
    const uint8_t* r = mu_bip_buffer_peek(&bip, &rem);
    while (r && rem > 0u) {
        for (uint32_t k = 0u; k < rem; ++k)
            CHECK(r[k] == (uint8_t)((rseq + k) & 0xFFu), "bip tail");
        rseq += rem;
        mu_bip_buffer_consume(&bip, rem);
        r = mu_bip_buffer_peek(&bip, &rem);
    }
    CHECK(wseq == rseq && mu_bip_buffer_committed_bytes(&bip) == 0u, "bip full drain");
    mu_bip_buffer_destroy(&bip);
}

typedef struct mpmc_ctx {
    mu_mpmc_queue* q;
    uint32_t       tid;
    uint32_t       items_per_prod;
    mu_atomic32_t* cons_done;
    uint64_t       sum;
    uint32_t       count;
} mpmc_ctx;

static void* mpmc_producer(void* arg)
{
    mpmc_ctx* c    = (mpmc_ctx*)arg;
    uint32_t  base = c->tid * c->items_per_prod;
    for (uint32_t i = 0u; i < c->items_per_prod; ++i) {
        uint64_t val = (uint64_t)(base + i + 1u);
        while (!mu_mpmc_queue_push(c->q, &val)) mu_cpu_relax();
    }
    return NULL;
}

static void* mpmc_consumer(void* arg)
{
    mpmc_ctx* c     = (mpmc_ctx*)arg;
    uint32_t  total = 4u * c->items_per_prod;
    for (;;) {
        uint64_t val = 0ull;
        if (mu_mpmc_queue_pop(c->q, &val)) {
            c->sum += val;
            ++c->count;
            uint32_t got = mu_atomic32_fetch_add(c->cons_done, 1u) + 1u;
            if (got >= total) break;
        } else {
            if (mu_atomic32_load_acquire(c->cons_done) >= total) break;
            mu_cpu_relax();
        }
    }
    return NULL;
}

static void test_mpmc_mt(void)
{
    mu_mpmc_queue q;
    CHECK(mu_mpmc_queue_init(&q, sizeof(uint64_t), 512u), "mpmc init");
    mu_atomic32_t done;
    mu_atomic32_init(&done, 0u);
    const uint32_t N = 25000u;

    mpmc_ctx            pctx[4], cctx[4];
    mu_ts_thread_handle ph[4], ch[4];
    for (uint32_t i = 0u; i < 4u; ++i) {
        pctx[i] = (mpmc_ctx){ &q, i, N, &done, 0ull, 0u };
        cctx[i] = (mpmc_ctx){ &q, i, N, &done, 0ull, 0u };
        CHECK(mu_ts_thread_start(&ph[i], mpmc_producer, &pctx[i]), "mpmc start prod");
        CHECK(mu_ts_thread_start(&ch[i], mpmc_consumer, &cctx[i]), "mpmc start cons");
    }
    for (uint32_t i = 0u; i < 4u; ++i) {
        mu_ts_thread_join(ph[i]);
        mu_ts_thread_join(ch[i]);
    }
    uint64_t total_items = 4ull * N;
    uint64_t expect_sum  = (total_items * (total_items + 1ull)) / 2ull;
    uint64_t got_sum     = 0ull;
    uint32_t got_cnt     = 0u;
    for (uint32_t i = 0u; i < 4u; ++i) {
        got_sum += cctx[i].sum;
        got_cnt += cctx[i].count;
    }
    CHECK(got_cnt == (uint32_t)total_items && got_sum == expect_sum,
          "mpmc 4P4C zero-loss exact sum");
    mu_mpmc_queue_destroy(&q);
}

static void test_ecs_phase3(void)
{
    mu_ecs_paged_pool pp;
    mu_ecs_paged_pool_init(&pp, sizeof(float));
    mu_ecs_entity e1    = mu_ecs_entity_make(12u, 1u);
    mu_ecs_entity e2    = mu_ecs_entity_make(500000u, 1u);
    mu_ecs_entity stale = mu_ecs_entity_make(500000u, 2u);
    float* p1 = (float*)mu_ecs_paged_pool_add(&pp, e1);
    float* p2 = (float*)mu_ecs_paged_pool_add(&pp, e2);
    *p1 = 10.0f;
    *p2 = 20.0f;
    CHECK(pp.size == 2u && pp.page_cap < 1024u, "ecs paged_pool sparse footprint");
    CHECK(mu_ecs_paged_pool_has(&pp, e2) && !mu_ecs_paged_pool_has(&pp, stale),
          "ecs paged_pool gen");
    mu_ecs_paged_pool_remove(&pp, e1);
    CHECK(!mu_ecs_paged_pool_has(&pp, e1) && *(float*)mu_ecs_paged_pool_get(&pp, e2) == 20.0f,
          "ecs paged_pool swap remove");
    mu_ecs_paged_pool_free(&pp);

    uint32_t          sizes[3] = { sizeof(float), sizeof(float), sizeof(uint32_t) };
    mu_ecs_archetype  arch;
    CHECK(mu_ecs_archetype_init(&arch, sizes, 3u, 64u), "ecs archetype init");
    CHECK((((uintptr_t)mu_ecs_archetype_col(&arch, 0) & 63u) == 0u) &&
              (((uintptr_t)mu_ecs_archetype_col(&arch, 1) & 63u) == 0u) &&
              (((uintptr_t)mu_ecs_archetype_col(&arch, 2) & 63u) == 0u),
          "ecs archetype 64B align");
    for (uint32_t i = 0u; i < 300u; ++i) {
        mu_ecs_entity e  = mu_ecs_entity_make(i * 50u + 1u, 1u);
        float         px = (float)i, vx = 2.0f;
        uint32_t      id      = i;
        const void*   vals[3] = { &px, &vx, &id };
        CHECK(mu_ecs_archetype_add(&arch, e, vals) == i, "ecs archetype add");
    }
    mu_ecs_archetype_remove(&arch, mu_ecs_entity_make(10u * 50u + 1u, 1u));
    CHECK(arch.size == 299u && ((uint32_t*)mu_ecs_archetype_col(&arch, 2))[10] == 299u,
          "ecs archetype swap-remove");
    mu_ecs_archetype_free(&arch);
}

/* =========================================================================
 * Phase 4: PHF, String Interning, Sparse ID Alloc, 32B Kd-Tree, Trace Ring,
 *          LZ/FOR Compression, Dynamic BVH
 * ========================================================================= */

static void test_phf_and_intern_and_idalloc(void)
{
    uint64_t keys[1000], vals[1000];
    uint64_t rng = 42ull;
    for (uint32_t i = 0u; i < 1000u; ++i) {
        keys[i] = (i == 0u) ? 0ull : (i == 1u ? UINT64_MAX : splitmix(&rng));
        vals[i] = (uint64_t)i * 19ull + 5ull;
    }
    mu_phf phf;
    mu_phf_init(&phf);
    CHECK(mu_phf_build(&phf, keys, vals, 1000u, 99ull), "phf build 1000");
    for (uint32_t i = 0u; i < 1000u; ++i) {
        uint64_t out = 0ull;
        CHECK(mu_phf_lookup(&phf, keys[i], &out) && out == vals[i], "phf fastrange lookup");
    }
    CHECK(!mu_phf_contains(&phf, UINT64_C(0xCAFEBABECAFEBABE)), "phf miss");
    mu_phf_destroy(&phf);

    mu_phf p1;
    mu_phf_init(&p1);
    uint64_t k1 = 777ull, v1 = 888ull, out1 = 0ull;
    CHECK(mu_phf_build(&p1, &k1, &v1, 1u, 1ull), "phf build n=1");
    CHECK(mu_phf_lookup(&p1, k1, &out1) && out1 == v1, "phf lookup n=1");
    mu_phf_destroy(&p1);

    mu_intern intr;
    CHECK(mu_intern_init(&intr, 1024u, 64u), "intern init");
    const char* samples[6] = {
        "", "a", "abcd", "abcdefgh", "abcdefgh1234",
        "a_very_long_string_exceeding_32_bytes_0123456789ABCDEF!"
    };
    uint32_t ids[6];
    for (uint32_t i = 0u; i < 6u; ++i) {
        ids[i] = mu_intern_get(&intr, samples[i]);
        CHECK(ids[i] != MU_INVALID_INDEX, "intern get");
        CHECK(mu_intern_find_n(&intr, samples[i], (uint32_t)strlen(samples[i])) == ids[i],
              "intern find_n parity");
    }
    const char emb1[5] = { 'x', '\0', 'y', 'z', '1' };
    const char emb2[5] = { 'x', '\0', 'y', 'z', '2' };
    uint32_t   e1      = mu_intern_get_n(&intr, emb1, 5u);
    uint32_t   e2      = mu_intern_get_n(&intr, emb2, 5u);
    CHECK(e1 != e2 && mu_intern_len(&intr, e1) == 5u, "intern binary embedded nul");
    mu_intern_destroy(&intr);

    mu_id_alloc_sparse sp;
    CHECK(mu_id_alloc_sparse_init(&sp), "sparse_id init");
    bool zero_eager = true;
    for (unsigned s = 0u; s < MU_ID_ALLOC_SPARSE_SEGMENTS; ++s) {
        if (sp.segment[s].data != NULL) {
            zero_eager = false;
            break;
        }
    }
    CHECK(zero_eager, "sparse_id 0 heap allocs on init");
    uint32_t high = (500u * MU_ID_ALLOC_SPARSE_IDS_PER_SEGMENT) + 17u;
    mu_id_alloc_sparse_reserve(&sp, high);
    CHECK(sp.segment[500].data != NULL && sp.segment[1].data == NULL, "sparse_id lazy single seg");
    uint32_t rbase = mu_id_alloc_sparse_alloc_range(&sp, 40u);
    CHECK(rbase != MU_INVALID_INDEX && rbase == 0u, "sparse_id alloc_range");
    for (uint32_t j = 0u; j < 40u; ++j) mu_id_alloc_sparse_free(&sp, rbase + j);
    mu_id_alloc_sparse_free(&sp, high);
    mu_id_alloc_sparse_fini(&sp);
}

static void* trace_worker(void* arg)
{
    int id = *(int*)arg;
    for (int i = 0; i < 300; ++i) {
        MU_TRACE_SCOPE(id & 1 ? "worker_odd" : "worker_even") {
            volatile int x = i * 3;
            (void)x;
        }
    }
    return NULL;
}

static void test_kdtree_and_profile(void)
{
    CHECK(sizeof(mu_kdtree_node) == 32u, "kdtree_node packed 32B");

    uint64_t          c0  = mu_perf_rdtsc();
    uint64_t          c1  = mu_perf_rdtsc_fenced();
    volatile uint32_t acc = 0u;
    for (uint32_t i = 0u; i < 1000u; ++i) acc += i;
    uint64_t c2 = mu_perf_rdtsc_fenced();
    CHECK(c0 > 0ull && c2 >= c1 && acc > 0u, "rdtsc monotonic nonzero");

    mu_profile_trace_clear();
    mu_ts_thread_handle th[4];
    int tids[4] = { 0, 1, 2, 3 };
    for (int i = 0; i < 4; ++i) CHECK(mu_ts_thread_start(&th[i], trace_worker, &tids[i]), "trace start");
    for (int i = 0; i < 4; ++i) mu_ts_thread_join(th[i]);

    CHECK(mu_profile_trace_count() == 1200u, "trace captured 1200 MT events");
    MuProfileTraceEvent ev;
    CHECK(mu_profile_trace_get(0u, &ev) && ev.tid >= 1u &&
              (strcmp(ev.name, "worker_odd") == 0 || strcmp(ev.name, "worker_even") == 0),
          "trace event valid content");

    const char* jpath = "/tmp/mu_dod_trace.json";
    remove(jpath);
    CHECK(mu_profile_export_chrome_json(jpath), "trace chrome json export");
    FILE* fp = fopen(jpath, "rb");
    CHECK(fp != NULL, "trace json exists");
    if (fp) {
        char head[32] = { 0 };
        size_t n = fread(head, 1u, 17u, fp);
        head[n] = '\0';
        CHECK(strncmp(head, "{\"traceEvents\":[{", 17) == 0, "chrome json valid prefix");
        fclose(fp);
    }
    remove(jpath);
    mu_profile_trace_clear();
}

static void test_compress(void)
{
    uint8_t c_empty[16], d_empty[16];
    size_t  cl = mu_lz_compress("", 0u, c_empty, sizeof(c_empty));
    CHECK(cl == 4u && mu_lz_decompress(c_empty, cl, d_empty, sizeof(d_empty)) == 0u,
          "lz empty roundtrip");

    char raw[8192];
    for (size_t i = 0u; i < sizeof(raw); ++i)
        raw[i] = (char)('A' + ((i / 17u + i % 13u) % 6u));
    size_t   cb   = mu_lz_compress_bound(sizeof(raw));
    uint8_t* comp = (uint8_t*)malloc(cb);
    uint8_t* dec  = (uint8_t*)malloc(sizeof(raw));
    size_t   csz  = mu_lz_compress(raw, sizeof(raw), comp, cb);
    CHECK(csz != MU_COMPRESS_ERROR && csz < sizeof(raw), "lz shrinks repetitive");
    size_t dsz = mu_lz_decompress(comp, csz, dec, sizeof(raw));
    CHECK(dsz == sizeof(raw) && memcmp(raw, dec, sizeof(raw)) == 0, "lz repetitive decode");

    bool trunc_safe = true;
    for (size_t cut = 0u; cut < csz; ++cut) {
        if (mu_lz_decompress(comp, cut, dec, sizeof(raw)) != MU_COMPRESS_ERROR) {
            trunc_safe = false;
            break;
        }
    }
    CHECK(trunc_safe, "lz rejects every truncated offset");

    uint64_t rng = 777ull;
    uint8_t  rbuf[513];
    for (size_t i = 0u; i < sizeof(rbuf); ++i) rbuf[i] = (uint8_t)splitmix(&rng);
    size_t rc = mu_lz_compress(rbuf, sizeof(rbuf), comp, cb);
    size_t rd = mu_lz_decompress(comp, rc, dec, sizeof(rbuf));
    CHECK(rc != MU_COMPRESS_ERROR && rd == sizeof(rbuf) && memcmp(rbuf, dec, sizeof(rbuf)) == 0,
          "lz incompressible roundtrip");
    free(comp);
    free(dec);

    const uint32_t FN = 300u;
    uint32_t       f_in[300], f_out[300];
    for (uint32_t i = 0u; i < 128u; ++i) f_in[i] = 424242u;
    for (uint32_t i = 128u; i < 256u; ++i) f_in[i] = 1000000u + (i & 31u);
    for (uint32_t i = 256u; i < 300u; ++i) f_in[i] = (uint32_t)splitmix(&rng);

    uint8_t  fbuf[2048];
    size_t   fsz    = mu_for_compress_u32(f_in, FN, fbuf, sizeof(fbuf));
    uint32_t fout_n = mu_for_decompress_u32(fbuf, fsz, f_out, FN);
    CHECK(fsz < 400u && fout_n == FN && memcmp(f_in, f_out, sizeof(f_in)) == 0,
          "for_u32 exact roundtrip");
    CHECK(mu_for_decompress_u32(fbuf, fsz - 1u, f_out, FN) == UINT32_MAX,
          "for_u32 rejects truncation");
}

static uint32_t g_pair_hits = 0u;
static uint8_t  g_pair_mat[300][300];

static bool dbvh_pair_cb(uint32_t a, uint32_t b, void* user)
{
    (void)user;
    uint32_t lo = a < b ? a : b;
    uint32_t hi = a < b ? b : a;
    if (lo < 300u && hi < 300u) g_pair_mat[lo][hi] = 1u;
    ++g_pair_hits;
    return true;
}

static void test_dbvh(void)
{
    mu_dbvh dbvh;
    CHECK(mu_dbvh_init(&dbvh, 64u, 0.25f), "dbvh init");
    enum { EN = 250 };
    mu_aabb  boxes[EN];
    uint32_t proxies[EN];
    uint8_t  alive[EN];
    uint64_t rng = 13579ull;

    for (uint32_t i = 0u; i < EN; ++i) {
        float x    = (float)((int32_t)(splitmix(&rng) % 40u) - 20);
        float y    = (float)((int32_t)(splitmix(&rng) % 40u) - 20);
        float z    = (float)((int32_t)(splitmix(&rng) % 40u) - 20);
        float w    = 0.5f + (float)(splitmix(&rng) % 4u) * 0.5f;
        boxes[i]   = (mu_aabb){ { x, y, z }, { x + w, y + w, z + w } };
        proxies[i] = mu_dbvh_insert(&dbvh, &boxes[i], i);
        alive[i]   = 1u;
        CHECK(proxies[i] != MU_DBVH_NIL, "dbvh insert");
    }

    uint32_t skipped = 0u;
    for (uint32_t i = 0u; i < 100u; ++i) {
        mu_aabb b    = boxes[i];
        float   d[3] = { 0.05f, 0.0f, 0.0f };
        for (int k = 0; k < 3; ++k) {
            b.min[k] += d[k];
            b.max[k] += d[k];
        }
        boxes[i] = b;
        if (!mu_dbvh_move(&dbvh, proxies[i], &boxes[i], d)) ++skipped;
    }
    CHECK(skipped == 100u, "dbvh micro-moves stay inside fattened bounds");

    for (uint32_t i = 0u; i < 60u; ++i) {
        mu_aabb b    = boxes[i];
        float   d[3] = { 5.0f, -3.0f, 2.0f };
        for (int k = 0; k < 3; ++k) {
            b.min[k] += d[k];
            b.max[k] += d[k];
        }
        boxes[i] = b;
        CHECK(mu_dbvh_move(&dbvh, proxies[i], &boxes[i], d), "dbvh macro-move");
    }

    for (uint32_t i = 0u; i < 50u; ++i) {
        mu_dbvh_remove(&dbvh, proxies[i * 4u]);
        alive[i * 4u] = 0u;
    }
    CHECK(dbvh.leaf_count == 200u, "dbvh leaf_count");

    mu_aabb  q   = { { -6.0f, -6.0f, -6.0f }, { 8.0f, 8.0f, 8.0f } };
    uint32_t qids[EN];
    int      ovf = 0;
    uint32_t qn  = mu_dbvh_query_aabb(&dbvh, &q, qids, EN, &ovf);
    uint8_t  hit_set[EN] = { 0 };
    for (uint32_t i = 0u; i < qn; ++i) hit_set[qids[i]] = 1u;
    bool all_found = (ovf == 0);
    for (uint32_t i = 0u; i < EN; ++i) {
        if (alive[i] && mu_aabb_intersects_aabb(&boxes[i], &q) && !hit_set[i])
            all_found = false;
    }
    CHECK(all_found, "dbvh query_aabb exact coverage");

    mu_ray      r     = { { 0.0f, 0.0f, 0.0f }, { 1.0f, 0.0f, 0.0f } };
    mu_dbvh_hit rhit  = mu_dbvh_query_ray(&dbvh, &r, 1000.0f);
    float       ref_t = 1000.0f;
    bool        ref_hit = false;
    for (uint32_t i = 0u; i < EN; ++i) {
        if (!alive[i]) continue;
        float inv[3] = { 1.0f, 0.0f, 0.0f }, tn = 0.0f;
        if (mu_dbvh__ray_near(&r, inv, 6u, &dbvh.nodes[proxies[i]].bounds, &tn) && tn <= ref_t) {
            ref_t   = tn;
            ref_hit = true;
        }
    }
    CHECK(rhit.hit == ref_hit && (!ref_hit || fabsf(rhit.t - ref_t) < 1e-4f),
          "dbvh query_ray matches exact leaf-fattened min t");

    memset(g_pair_mat, 0, sizeof(g_pair_mat));
    g_pair_hits = 0u;
    mu_dbvh_query_pairs(&dbvh, dbvh_pair_cb, NULL);
    bool pairs_ok = true;
    for (uint32_t i = 0u; i < EN; ++i) {
        if (!alive[i]) continue;
        for (uint32_t j = i + 1u; j < EN; ++j) {
            if (alive[j] && mu_aabb_intersects_aabb(&boxes[i], &boxes[j]) && !g_pair_mat[i][j])
                pairs_ok = false;
        }
    }
    CHECK(pairs_ok, "dbvh query_pairs exact coverage");
    mu_dbvh_destroy(&dbvh);
}

/* =========================================================================
 * Phase 5: Particles single-slab + radix depth sort, Slab Manager MT contention,
 *          Sorted Map radix + branchless lookup + aligned grow, Zero-init HT
 * ========================================================================= */

typedef struct MTEntry {
    mu_slab_manager_entry entry;
    uint32_t              owner;
} MTEntry;

typedef struct MTSlab {
    mu_slab_manager_slab slab;
    MTEntry              entries[4];
} MTSlab;

typedef struct MTState {
    mu_atomic32_t alloc_slabs;
    mu_atomic32_t free_slabs;
    uint32_t      per_slab;
} MTState;

static mu_slab_manager_slab* mt_slab_alloc(void* priv, unsigned heap,
                                           unsigned entry_size, unsigned group_index)
{
    MU_UNUSED(heap);
    MTState* st = (MTState*)priv;
    MTSlab*  s  = (MTSlab*)MU_CALLOC(1, sizeof(*s));
    if (!s) return NULL;
    mu_slab_manager_slab_init(&s->slab, group_index, entry_size, st->per_slab);
    for (unsigned i = 0u; i < st->per_slab; ++i)
        mu_slab_manager_slab_add_entry(&s->slab, &s->entries[i].entry);
    mu_atomic32_fetch_add(&st->alloc_slabs, 1u);
    return &s->slab;
}

static void mt_slab_free(void* priv, mu_slab_manager_slab* slab)
{
    MTState* st = (MTState*)priv;
    mu_atomic32_fetch_add(&st->free_slabs, 1u);
    MU_FREE(MU_CONTAINER_OF(slab, MTSlab, slab));
}

static bool mt_slab_can_reclaim(void* priv, mu_slab_manager_entry* entry)
{
    MU_UNUSED(priv);
    MU_UNUSED(entry);
    return true;
}

typedef struct SlabWorkerArg {
    mu_slab_manager* mgr;
    uint32_t         iters;
    mu_atomic32_t*   failures;
} SlabWorkerArg;

static void* slab_worker_fn(void* arg)
{
    SlabWorkerArg* wa = (SlabWorkerArg*)arg;
    mu_slab_manager_entry* held[4];
    for (uint32_t it = 0u; it < wa->iters; ++it) {
        for (int k = 0; k < 4; ++k) {
            held[k] = mu_slab_manager_alloc_reclaimed(wa->mgr, 16u, 0u, false);
            if (!held[k]) mu_atomic32_fetch_add(wa->failures, 1u);
        }
        for (int k = 0; k < 4; ++k) {
            if (held[k]) mu_slab_manager_free(wa->mgr, held[k]);
        }
        if ((it & 7u) == 0u) mu_slab_manager_reclaim(wa->mgr);
    }
    return NULL;
}

static void test_phase5_fixes(void)
{
    /* 1. mu_particles single-slab layout, alignment & radix depth sort stability */
    mu_particles p;
    CHECK(mu_particles_init(&p, 512u), "particles single-slab init");
    CHECK(((uintptr_t)p.px & 63u) == 0u, "particles slab 64B aligned");

    for (uint32_t i = 0u; i < 512u; ++i) {
        float x = (float)(i & 15u) * 3.0f; /* repeating 0, 3, ..., 45 for equal-dist stability */
        mu_particles_spawn(&p, x, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 5.0f, 1.0f, 0xFFFFFFFFu, i + 1u);
    }
    uint32_t order[512];
    mu_particles_sort_by_depth(&p, 0.0f, 0.0f, 0.0f, order);
    bool depth_ok = true;
    for (uint32_t i = 1u; i < 512u; ++i) {
        float d_prev = p.px[order[i - 1u]] * p.px[order[i - 1u]];
        float d_curr = p.px[order[i]] * p.px[order[i]];
        if (d_prev < d_curr) {
            depth_ok = false;
            break;
        }
        if (d_prev == d_curr && order[i - 1u] >= order[i]) {
            depth_ok = false;
            break;
        }
    }
    CHECK(depth_ok, "particles radix depth sort descending + equal-key stable");
    mu_particles_destroy(&p);

    /* 2. mu_slab_manager MT contention stress (per_slab=1 worst-case exhaustion & per_slab=4) */
    for (unsigned per = 1u; per <= 4u; per += 3u) {
        MTState         st = { { 0 }, { 0 }, per };
        mu_slab_manager mgr;
        CHECK(mu_slab_manager_init(&mgr, 4u, 6u, 1u, false, &st,
                                   mt_slab_can_reclaim, mt_slab_alloc, mt_slab_free),
              "slab_manager mt init");
        mu_atomic32_t failures;
        mu_atomic32_init(&failures, 0u);
        SlabWorkerArg       args[4];
        mu_ts_thread_handle th[4];
        for (int i = 0; i < 4; ++i) {
            args[i] = (SlabWorkerArg){ &mgr, 600u, &failures };
            CHECK(mu_ts_thread_start(&th[i], slab_worker_fn, &args[i]), "slab mt thread start");
        }
        for (int i = 0; i < 4; ++i) mu_ts_thread_join(th[i]);
        mu_slab_manager_deinit(&mgr);
        CHECK(mu_atomic32_load_acquire(&failures) == 0u, "slab_manager mt zero alloc failures");
        CHECK(mu_atomic32_load_acquire(&st.alloc_slabs) > 0u &&
                  mu_atomic32_load_acquire(&st.alloc_slabs) ==
                      mu_atomic32_load_acquire(&st.free_slabs),
              "slab_manager mt all slabs reclaimed cleanly");
    }
    mu_slab_manager bad_mgr;
    CHECK(!mu_slab_manager_init(&bad_mgr, 0u, 29u, 0x20000000u, true, &bad_mgr,
                                mt_slab_can_reclaim, mt_slab_alloc, mt_slab_free),
          "slab_manager rejects integer overflow");

    /* 3. mu_sorted_map radix sort + branchless lookup + aligned reserve */
    mu_sorted_map sm;
    CHECK(mu_sorted_map_init(&sm, sizeof(uint64_t), 32u), "sorted_map init 32");
    CHECK(((uintptr_t)sm.keys & 63u) == 0u, "sorted_map keys 64B aligned");
    for (uint32_t i = 0u; i < 2000u; ++i) {
        if (sm.count == sm.capacity) CHECK(mu_sorted_map_reserve(&sm, sm.capacity * 2u), "sorted_map grow");
        uint64_t k                    = (uint64_t)(2000u - i) * 97ull;
        sm.keys[sm.count]             = k;
        ((uint64_t*)sm.values)[sm.count] = k ^ UINT64_C(0xF00DF00DCAFEBABE);
        ++sm.count;
    }
    CHECK(((uintptr_t)sm.keys & 63u) == 0u, "sorted_map keys remain 64B aligned after grow");
    CHECK(mu_sorted_map_sort(&sm), "sorted_map radix sort 2000");
    bool sm_ok = true;
    for (uint32_t i = 0u; i < sm.count; ++i) {
        if (i > 0u && sm.keys[i - 1u] >= sm.keys[i]) sm_ok = false;
        uint64_t v = 0ull;
        if (!mu_sorted_map_get(&sm, sm.keys[i], &v) ||
            v != (sm.keys[i] ^ UINT64_C(0xF00DF00DCAFEBABE)))
            sm_ok = false;
        if (mu_sorted_map_find(&sm, sm.keys[i] + 1ull) != NULL) sm_ok = false;
    }
    CHECK(sm_ok && mu_sorted_map_find(&sm, 1ull) == NULL &&
              mu_sorted_map_find(&sm, UINT64_MAX) == NULL,
          "sorted_map branchless binary search hits & misses");
    mu_sorted_map_destroy(&sm);

    /* 4. Zero-initialized {0} mu_ht_u64_t & mu_ht_u64_set_t (allocator/free parity) */
    mu_ht_u64_t     zht  = { 0 };
    mu_ht_u64_set_t zset = { 0 };
    for (uint64_t i = 1u; i <= 512u; ++i) {
        CHECK(mu_ht_u64_put(&zht, i * 13ull, i), "zero-init ht put");
        mu_ht_u64_set_put(&zset, i * 13ull);
    }
    CHECK(((uintptr_t)zht.ctrl & 63u) == 0u && ((uintptr_t)zset.ctrl & 63u) == 0u,
          "zero-init ht default alloc 64B aligned");
    for (uint64_t i = 1u; i <= 512u; ++i) {
        uint64_t* gp = mu_ht_u64_get(&zht, i * 13ull);
        CHECK(gp && *gp == i, "zero-init ht lookup");
        CHECK(mu_ht_u64_set_contains(&zset, i * 13ull), "zero-init ht_set contains");
        if (i & 1u) {
            mu_ht_u64_del(&zht, i * 13ull);
            mu_ht_u64_set_del(&zset, i * 13ull);
        }
    }
    CHECK(mu_ht_u64_shrink(&zht) && mu_ht_u64_set_shrink(&zset), "zero-init ht shrink");
    mu_ht_u64_destroy(&zht);
    mu_ht_u64_set_destroy(&zset);
}

/* =========================================================================
 * Phase 6: P0/P1/P2 Regression Gates (timer_wheel, string_arena, bitserial,
 *          chunked_array, csr, spatial_hash2, sparse_bitset, dag, bvh,
 *          loose_octree, four_heap, vdb_tree, voxel_dag, range_remap,
 *          bloom_simd256, xor8)
 * ========================================================================= */

typedef struct TWCancelCtx {
    mu_timer_wheel* tw;
    uint32_t        cancel_id;
    uint32_t        fired_mask;
    uint32_t        new_id;
    uint32_t        fires;
} TWCancelCtx;

static void tw_cancel_cb(uint32_t id, uint64_t user_data, void* ctx)
{
    (void)id;
    TWCancelCtx* c = (TWCancelCtx*)ctx;
    c->fired_mask |= (uint32_t)user_data;
    ++c->fires;
    if (user_data == 1ull && c->cancel_id != MU_TW_INVALID) {
        mu_timer_cancel(c->tw, c->cancel_id);
        c->cancel_id = MU_TW_INVALID;
        c->new_id    = mu_timer_schedule(c->tw, 10ull, 8ull);
    }
}

static void dag_count_cb(mu_dag_node* node, void* data)
{
    (void)node;
    ++(*(uint32_t*)data);
}

static void test_phase6_fixes(void)
{
    /* 1. mu_timer_wheel: sibling cancel + reschedule inside step callback (UAF/freelist fix) */
    mu_timer_wheel tw;
    CHECK(mu_timer_wheel_init(&tw, 16u, 0ull), "tw init");
    CHECK(((uintptr_t)tw.nodes & 63u) == 0u, "tw nodes 64B aligned");
    uint32_t t0 = mu_timer_schedule(&tw, 5ull, 1ull);
    uint32_t t1 = mu_timer_schedule(&tw, 5ull, 2ull);
    uint32_t t2 = mu_timer_schedule(&tw, 5ull, 4ull);
    /* Head of bucket holds t2 -> t1 -> t0, or t0/t1/t2: cancel whichever sibling is scheduled. */
    TWCancelCtx tctx = { &tw, t1, 0u, MU_TW_INVALID, 0u };
    /* Arrange t1 directly behind fired t2 if LIFO head is t2: trigger cancel on t1 by tag=1 on first fire */
    mu_timer_cancel(&tw, t0);
    mu_timer_cancel(&tw, t1);
    mu_timer_cancel(&tw, t2);
    t1 = mu_timer_schedule(&tw, 5ull, 2ull);
    t2 = mu_timer_schedule(&tw, 5ull, 4ull);
    t0 = mu_timer_schedule(&tw, 5ull, 1ull); /* LIFO head! fires FIRST */
    tctx.cancel_id = t1;                     /* t1 is middle sibling right behind t0! */
    uint32_t step_fired = mu_timer_wheel_advance_to(&tw, 5ull, tw_cancel_cb, &tctx);
    CHECK(step_fired == 2u && tctx.fires == 2u, "tw fires 2 (t0 + t2), skipped cancelled t1");
    CHECK((tctx.fired_mask & 2u) == 0u && (tctx.fired_mask & 5u) == 5u,
          "tw cancelled middle sibling never double-fires");
    CHECK(tw.active_count == 1u && tctx.new_id != MU_TW_INVALID, "tw active_count == 1 after resched");
    CHECK(mu_timer_wheel_advance_to(&tw, 15ull, tw_cancel_cb, &tctx) == 1u &&
              (tctx.fired_mask & 8u) == 8u && tw.active_count == 0u,
          "tw rescheduled timer fires cleanly");
    mu_timer_wheel_destroy(&tw);

    /* 2. mu_bitserial delta symmetric range & overflow safety */
    uint8_t       bs_buf[64];
    mu_bit_writer bw;
    mu_bit_reader br;
    mu_bit_writer_init(&bw, bs_buf, sizeof(bs_buf));
    /* bits=4 -> bias=8 -> valid diffs strictly < 8 ([-7..+7]) */
    CHECK(!mu_bit_write_delta(&bw, 100u, 108u, 4u), "bitserial rejects +8 colliding delta at bits=4");
    CHECK(!mu_bit_write_delta(&bw, 100u, 92u, 4u), "bitserial rejects -8 overflow delta at bits=4");
    CHECK(!mu_bit_write_delta(&bw, 100u, 101u, 1u), "bitserial rejects +1 at bits=1");
    CHECK(mu_bit_write_delta(&bw, 100u, 100u, 1u), "bitserial accepts 0 delta at bits=1");
    CHECK(mu_bit_write_delta(&bw, 100u, 107u, 4u), "bitserial accepts +7 at bits=4");
    CHECK(mu_bit_write_delta(&bw, 100u, 93u, 4u), "bitserial accepts -7 at bits=4");
    mu_bit_reader_init(&br, bs_buf, sizeof(bs_buf));
    uint32_t dv = 0u;
    CHECK(mu_bit_read_delta(&br, 1u, 100u, &dv) && dv == 100u, "bitserial reads 0 delta");
    CHECK(mu_bit_read_delta(&br, 4u, 100u, &dv) && dv == 107u, "bitserial reads +7 delta");
    CHECK(mu_bit_read_delta(&br, 4u, 100u, &dv) && dv == 93u, "bitserial reads -7 delta");

    /* 3. mu_chunked_u32_pool + mu_string_arena guards */
    mu_string_arena sa;
    mu_string_arena_init(&sa);
    uint32_t si = 0u;
    CHECK(mu_string_arena_push(&sa, "hello", &si) && si == 0u, "string_arena push 0");
    CHECK(mu_string_arena_push(&sa, "world", &si) && si == 1u &&
              strcmp(mu_string_arena_get(&sa, 1u), "world") == 0,
          "string_arena push 1");
    mu_string_arena_free(&sa);

    /* Fake maxed capacity near MU_CHUNKED_U32_NONE should refuse instead of looping infinitely */
    mu_chunked_u32_pool cp;
    mu_chunked_u32_pool_init(&cp, 0u);
    cp.chunk_capacity = MU_CHUNKED_U32_NONE - 1u;
    mu_chunked_u32_array ca;
    mu_chunked_u32_array_init(&ca);
    CHECK(!mu_chunked_u32_array_push(&cp, &ca, 7u), "chunked_pool refuses overflow without inf loop");
    cp.chunk_capacity = 0u;
    mu_chunked_u32_pool_deinit(&cp);

    /* 4. mu_csr OOB edge skipping + 0-edge + high-degree radix sort */
    uint32_t csr_a[220], csr_b[220];
    for (uint32_t i = 0u; i < 200u; ++i) {
        csr_a[i] = 0u;
        csr_b[i] = 200u - 1u - i;
    }
    for (uint32_t i = 200u; i < 220u; ++i) {
        csr_a[i] = 9999u; /* OOB -> skipped */
        csr_b[i] = 1u;
    }
    mu_csr csr;
    mu_csr_init(&csr);
    CHECK(mu_csr_build(&csr, 250u, csr_a, csr_b, 220u, false), "csr build with OOB + hub");
    CHECK(csr.edge_count == 200u && csr.offsets[csr.node_count] == 200u,
          "csr edge_count matches offsets[node_count]");
    CHECK(csr.cols[0] == 0u && csr.cols[199] == 199u, "csr radix sorted 200-edge hub");
    CHECK(mu_csr_build(&csr, 8u, NULL, NULL, 0u, false) && csr.edge_count == 0u,
          "csr handles 0 edges safely");
    mu_csr_destroy(&csr);

    /* 5. mu_spatial_hash2 NaN / huge radius / negative radius */
    float sx[3] = { 0.0f, 5.0f, 10.0f };
    float sy[3] = { 0.0f, 5.0f, 10.0f };
    mu_spatial_hash2 sh;
    mu_spatial_hash2_init(&sh);
    CHECK(!mu_spatial_hash2_build(&sh, sx, sy, 3u, NAN), "spatial_hash2 rejects NaN cell");
    float nans[3] = { 0.0f, NAN, 1.0f };
    CHECK(!mu_spatial_hash2_build(&sh, nans, sy, 3u, 1.0f), "spatial_hash2 rejects NaN point");
    CHECK(mu_spatial_hash2_build(&sh, sx, sy, 3u, 2.0f), "spatial_hash2 build valid");
    uint32_t sh_out[4];
    CHECK(mu_spatial_hash2_query(&sh, sx, sy, 5.0f, 5.0f, 1e20f, sh_out, 4u) == 3u,
          "spatial_hash2 huge radius does not wrap");
    CHECK(mu_spatial_hash2_query(&sh, sx, sy, 5.0f, 5.0f, -2.0f, sh_out, 4u) == 1u &&
              sh_out[0] == 1u,
          "spatial_hash2 negative radius acts as point query");
    mu_spatial_hash2_destroy(&sh);

    /* 6. mu_sparse_bitset UINT32_MAX + UINT32_MAX - 1 iteration */
    mu_sparse_bitset sb;
    mu_sparse_bitset_init(&sb);
    CHECK(mu_sparse_bitset_set(&sb, 7u), "sb set 7");
    CHECK(mu_sparse_bitset_set(&sb, UINT32_MAX - 1u), "sb set UINT32_MAX-1");
    CHECK(mu_sparse_bitset_set(&sb, UINT32_MAX), "sb set UINT32_MAX");
    uint32_t sb_seen = 0u, sb_last = 0u;
    mu_sparse_bitset_foreach(&sb, bit) {
        ++sb_seen;
        sb_last = bit;
    }
    CHECK(sb_seen == 3u && sb_last == UINT32_MAX, "sb foreach visits UINT32_MAX-1 and UINT32_MAX");
    uint32_t from_max = UINT32_MAX;
    CHECK(mu_sparse_bitset_next_set(&sb, &from_max) && from_max == UINT32_MAX,
          "sb next_set handles UINT32_MAX");
    mu_sparse_bitset_destroy(&sb);

    /* 7. mu_dag deep stack fallback (>64) + add_edge_max_data */
    mu_dag dag;
    mu_dag_init(&dag);
    mu_dag_node dnodes[100];
    for (int i = 0; i < 100; ++i) mu_dag_init_node(&dag, &dnodes[i]);
    for (int i = 0; i < 99; ++i)
        CHECK(mu_dag_add_edge_max_data(&dag, &dnodes[i], &dnodes[i + 1], (uintptr_t)i),
              "dag max_data insert");
    CHECK(mu_dag_add_edge_max_data(&dag, &dnodes[0], &dnodes[1], 999u) &&
              dnodes[0].edge_count == 1u && dnodes[0].edges[0].data == 999u,
          "dag max_data dedups & updates max");
    uint32_t dvis = 0u;
    CHECK(mu_dag_validate(&dag) && mu_dag_traverse_bottom_up(&dag, dag_count_cb, &dvis) && dvis == 100u,
          "dag validates & traverses 100-deep chain (>64 stack)");
    mu_dag_destroy(&dag);

    /* 8. mu_bvh subnormal/edge ray + 64B node alignment */
    mu_aabb bbox[3] = {
        { { 0.0f, 0.0f, 0.0f }, { 2.0f, 2.0f, 2.0f } },
        { { 5.0f, 0.0f, 0.0f }, { 7.0f, 2.0f, 2.0f } },
        { { 10.0f, 0.0f, 0.0f }, { 12.0f, 2.0f, 2.0f } }
    };
    mu_bvh bvh;
    mu_bvh_init(&bvh);
    CHECK(mu_bvh_build(&bvh, bbox, 3u, 1u) && ((uintptr_t)bvh.nodes & 63u) == 0u,
          "bvh nodes 64B aligned");
    mu_ray sub_ray = { { 0.0f, 1.0f, 1.0f }, { 1e-42f, 1.0f, 0.0f } }; /* tiny subnormal dx */
    mu_bvh_hit bh  = mu_bvh_query_ray(&bvh, &sub_ray);
    CHECK(bh.hit && bh.primitive == 0u && bh.t == 0.0f, "bvh subnormal parallel axis ray safe");
    mu_ray x_ray = { { -2.0f, 1.0f, 1.0f }, { 1.0f, 0.0f, 0.0f } };
    mu_bvh_hit xh = mu_bvh_query_ray(&bvh, &x_ray);
    CHECK(xh.hit && xh.primitive == 0u && fabsf(xh.t - 2.0f) < 1e-4f, "bvh hits closest box first");
    mu_bvh_destroy(&bvh);

    /* 9. mu_loose_octree frees temporary build scratch */
    mu_loose_octree3 loct;
    mu_loose_octree3_init(&loct);
    CHECK(mu_loose_octree3_build(&loct, bbox, 3u, 1u, 1.5f) && loct.scratch == NULL,
          "loose_octree frees scratch after build");
    mu_loose_octree3_destroy(&loct);

    /* 10. mu_four_heap 64B alignment & grow */
    mu_four_heap fh;
    CHECK(mu_four_heap_init(&fh, 16u), "four_heap init");
    CHECK(((uintptr_t)fh.keys & 63u) == 0u && ((uintptr_t)fh.values & 63u) == 0u,
          "four_heap 64B aligned");
    for (uint32_t i = 0u; i < 128u; ++i)
        CHECK(mu_four_heap_push(&fh, 128ull - i, 128u - i), "four_heap grow push");
    uint64_t hk = 0ull, prev_hk = 0ull;
    uint32_t hv = 0u;
    bool fh_ok  = true;
    for (uint32_t i = 0u; i < 128u; ++i) {
        if (!mu_four_heap_pop(&fh, &hk, &hv) || hk < prev_hk) fh_ok = false;
        prev_hk = hk;
    }
    CHECK(fh_ok && mu_four_heap_empty(&fh), "four_heap aligned order preserved");
    mu_four_heap_destroy(&fh);

    /* 11. mu_sparse_voxel_grid3 floor_div8 + mu_vdb_tree3 sample parity + mu_voxel_dag3 shrink */
    CHECK(mu_sparse_voxel_grid3__floor_div8(-1) == -1 &&
              mu_sparse_voxel_grid3__floor_div8(-8) == -1 &&
              mu_sparse_voxel_grid3__floor_div8(-9) == -2 &&
              mu_sparse_voxel_grid3__local(-1, -8, -9) == (7u | (0u << 3) | (7u << 6)),
          "sparse_voxel floor_div8 & local match negative coords");
    int32_t bx[2] = { 0, 1 }, by[2] = { 0, 0 }, bz[2] = { 0, 0 };
    float   bsamp[1024];
    for (uint32_t k = 0u; k < 512u; ++k) {
        bsamp[k]        = (float)((k & 7u) + ((k >> 3) & 7u) * 2u + ((k >> 6) & 7u) * 3u);
        bsamp[512u + k] = (float)(8u + (k & 7u) + ((k >> 3) & 7u) * 2u + ((k >> 6) & 7u) * 3u);
    }
    mu_sdf_volume3 sdf;
    mu_sdf_volume3_init(&sdf);
    float orig[3] = { 1.0f, -2.0f, 0.5f };
    CHECK(mu_sdf_volume3_build(&sdf, bx, by, bz, bsamp, 2u, 0.5f, orig, -99.0f), "sdf build 2 bricks");
    mu_vdb_tree3 vdb;
    mu_vdb3_init(&vdb);
    CHECK(mu_vdb_tree3_build(&vdb, &sdf), "vdb build");
    /* Compare interior fast path (local=2.25) AND brick boundary fallback (local=7.25) AND empty */
    float s_in_ref  = mu_sdf_volume3_sample_world(&sdf, orig[0] + 1.125f, orig[1] + 1.125f, orig[2] + 1.125f);
    float s_in_vdb  = mu_vdb_tree3_sample_world(&vdb, orig[0] + 1.125f, orig[1] + 1.125f, orig[2] + 1.125f);
    float s_bd_ref  = mu_sdf_volume3_sample_world(&sdf, orig[0] + 3.625f, orig[1] + 1.125f, orig[2] + 1.125f);
    float s_bd_vdb  = mu_vdb_tree3_sample_world(&vdb, orig[0] + 3.625f, orig[1] + 1.125f, orig[2] + 1.125f);
    float s_bg_vdb  = mu_vdb_tree3_sample_world(&vdb, 100.0f, 100.0f, 100.0f);
    CHECK(fabsf(s_in_ref - s_in_vdb) < 1e-4f && fabsf(s_bd_ref - s_bd_vdb) < 1e-4f &&
              s_bg_vdb == -99.0f,
          "vdb single-brick fast path + boundary + empty exact parity");
    mu_vdb3_destroy(&vdb);
    mu_sdf_volume3_destroy(&sdf);

    /* Invalid SDF key check */
    mu_sdf_volume3 bad_sdf;
    mu_sdf_volume3_init(&bad_sdf);
    bad_sdf.brick_count = 1u;
    CHECK(!mu_vdb_tree3_build(&vdb, &bad_sdf), "vdb rejects NULL keys on non-empty sdf");

    /* mu_voxel_dag3 shrinks deduplicated tiles */
    int32_t vox_x[2] = { 1, 9 }, vox_y[2] = { 1, 1 }, vox_z[2] = { 1, 1 };
    mu_sparse_voxel_grid3 svgrid;
    mu_sparse_voxel_grid3_init(&svgrid);
    CHECK(mu_sparse_voxel_grid3_build(&svgrid, vox_x, vox_y, vox_z, 2u), "svgrid build");
    mu_svo3 svo;
    mu_svo3_init(&svo);
    CHECK(mu_svo3_build(&svo, &svgrid), "svo build");
    mu_voxel_dag3 vdag;
    mu_voxel_dag3_init(&vdag);
    CHECK(mu_voxel_dag3_build(&vdag, &svo) && vdag.tile_count == 1u &&
              mu_voxel_dag3_contains(&vdag, 1, 1, 1) && mu_voxel_dag3_contains(&vdag, 9, 1, 1),
          "voxel_dag dedup + shrink works");
    mu_voxel_dag3_destroy(&vdag);
    mu_svo3_destroy(&svo);
    mu_sparse_voxel_grid3_destroy(&svgrid);

    /* 12. mu_range_remap branchless find + mu_bloom_simd256 + mu_xor8 64B alignment */
    mu_range_remap rm;
    mu_range_remap_init(&rm);
    CHECK(mu_range_remap_insert(&rm, 10u, 20u, (void*)(uintptr_t)1u) != NULL, "range 10..20");
    CHECK(mu_range_remap_insert(&rm, 30u, 40u, (void*)(uintptr_t)2u) != NULL, "range 30..40");
    CHECK(mu_range_remap_find(&rm, 10u) != NULL && mu_range_remap_find(&rm, 20u) != NULL &&
              mu_range_remap_find(&rm, 25u) == NULL && mu_range_remap_find(&rm, 9u) == NULL &&
              mu_range_remap_find(&rm, 40u) != NULL && mu_range_remap_find(&rm, 41u) == NULL,
          "range_remap CMOV find hits & gaps");
    mu_range_remap_destroy(&rm);

    mu_bloom_simd256 bf256;
    CHECK(mu_bloom_simd256_init(&bf256, 256u, 10u) && ((uintptr_t)bf256.blocks & 63u) == 0u,
          "bloom_simd256 64B aligned");
    mu_bloom_simd256_add(&bf256, 42ull);
    CHECK(mu_bloom_simd256_test(&bf256, 42ull), "bloom_simd256 test");
    mu_bloom_simd256_destroy(&bf256);

    uint64_t       xkeys[64];
    mu_xor8_filter xf;
    for (uint32_t i = 0u; i < 64u; ++i) xkeys[i] = (uint64_t)i * 997ull + 1ull;
    CHECK(mu_xor8_build(&xf, xkeys, 64u) && ((uintptr_t)xf.fingerprints & 63u) == 0u,
          "xor8 64B aligned");
    CHECK(mu_xor8_contains(&xf, xkeys[17]), "xor8 contains");
    mu_xor8_destroy(&xf);
}

int main(void)
{
    test_swiss_set();
    test_sort_phase3();
    test_simd_phase3();
    test_bplus_tree();
    test_stable_vec_and_handles_and_columnar();
    test_mmap_and_pscan_and_mpmc();
    test_mpmc_mt();
    test_ecs_phase3();
    test_phf_and_intern_and_idalloc();
    test_kdtree_and_profile();
    test_compress();
    test_dbvh();
    test_phase5_fixes();
    test_phase6_fixes();

    printf("test_dod_phase3_5: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
