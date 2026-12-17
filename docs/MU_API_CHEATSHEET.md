# `mu` API Cheat-Sheet (Canonical Winners & Exact Signatures)

**Verify:** `sh perf_test/check_headers.sh` · `make -C perf_test <module>-test`
**Linkage:** Most `mu/*.h` are header-only (`MU_INLINE`). Compile `mu.c` (1 TU) **only** if using `mu_bitset.h`, `mu_bulk_storage.h`, `mu_chunked_array.h`, `mu_id_pool.h`, `mu_multi_index.h`, `mu_sparse_set.h`, `mu_offset_allocator.h`, or `mu_profile.h`.

## Canonical Winners (Use These — Ignore Deprecated Overlap)
| Role | Canonical Winner | Deprecated / Avoid for New Code |
|---|---|---|
| Per-frame / fixed bump arena | `mu_frame_allocator.h` | `allocators.h`, `mu_allocators.h`, `mu_scope_stack.h` |
| Growable virtual-memory arena | `mu_vm_arena.h` | `mu_vm.h` directly |
| Conflict-free function scratch | `mu_scratch.h` | ad-hoc static buffers |
| GPU / buffer sub-allocator | `mu_offset_allocator.h` | custom freelists |
| *[MT]* Per-thread fixed-size pool | `mu_slab.h` (`mu_slab_manager.h` for fenced GPU heaps) | global `malloc` |
| General hash map / SoA map | `mu_swiss_map.h` (on `mu_hash_table.h`) | raw `mu_hash_table.h` |

## Exact 1-Line Signatures
- **`mu_array.h`**: `T *a = NULL; array_push(a, v); array_reserve(a, n); array_size(a); array_capacity(a); array_pop(a); array_clear(a); array_free(a);`
- **`mu_span.h`**: `mu_span_make(ptr, bytes); mu_span_from_array(arr); mu_span_slice(s, off, bytes); mu_span_f32_make(ptr, n); mu_span_u32_make(ptr, n);`
- **`mu_frame_allocator.h`**: `mu_frame_arena_init(&a, cap); mu_frame_arena_init_static(&a, mem, cap); mu_frame_arena_alloc(&a, sz, align); mu_frame_arena_reset(&a); mu_frame_arena_destroy(&a);`
- **`mu_scratch.h`**: `mu_scratch_pool_init(&p, mem, bytes); s = mu_scratch_begin(&p, conflict); mu_scratch_alloc(&s, sz, align); mu_scratch_end(&s);`
- **`mu_vm_arena.h`**: `mu_vm_arena_init(&a, reserve, chunk); mu_vm_arena_alloc(&a, sz, align); mu_vm_arena_reset(&a); mu_vm_arena_enable_hugepages(&a); mu_vm_arena_destroy(&a);`
- **`mu_offset_allocator.h`**: `oa_init(&a, size, max_allocs); al = oa_allocate(&a, sz); al = oa_allocate_aligned(&a, sz, align); oa_free(&a, al); oa_reset(&a); oa_destroy(&a);`
- **`mu_bitset.h`**: `mu_bitset_create_with_capacity(n); mu_bitset_set(bs, i); mu_bitset_reset(bs, i); mu_bitset_test(bs, i); mu_bitset_count(bs); mu_bitset_inplace_union(a, b); mu_bitset_free(bs);`
- **`mu_sparse_set.h`**: `mu_sparse_set_init(&s, cap); mu_sparse_set_insert(&s, v); mu_sparse_set_remove(&s, v); mu_sparse_set_contains(&s, v); mu_sparse_set_at(&s, idx); mu_sparse_set_destroy(&s);`
- **`mu_id_pool.h`**: `mu_id_pool_init(&p, n); mu_id_pool_create_id(&p, &id); mu_id_pool_destroy_id(&p, id); mu_id_pool_is_id(&p, id); mu_id_pool_deinit(&p);`
- **`mu_swiss_map.h`**: `mu_swiss_map_init(&m, expected); mu_swiss_map_set(&m, k64, v64); mu_swiss_map_get(&m, k64, &out); mu_swiss_map_remove(&m, k64); mu_swiss_map_destroy(&m);`
- **`mu_csr.h`**: `mu_csr_init(&g); mu_csr_build(&g, n, a, b, m, ...); mu_csr_degree(&g, u); mu_csr_row_begin(&g, u); mu_csr_row_end(&g, u); mu_csr_destroy(&g);`
- **`mu_sort.h`**: `mu_radix_sort_u32(keys, payload, n); mu_radix_sort_u64(keys, payload, n); mu_radix_sort_f32(keys, payload, n); mu_radix_sort_i32(keys, payload, n);`
- **`mu_spsc_queue.h`**: `mu_spsc_init(&q, elem_sz, cap); mu_spsc_push(&q, &e); mu_spsc_pop(&q, &out); mu_spsc_push_batch(&q, ptr, n); mu_spsc_pop_batch(&q, out, max); mu_spsc_destroy(&q);`
- **`mu_columnar.h`**: `mu_col_desc d[] = {{sizeof(float),"x"},{sizeof(uint32_t),"id"}}; mu_col_table_init(&t, d, 2, cap); mu_col_table_push_row(&t, vals, &row); mu_col_table_sum_f32(&t, 0); mu_col_table_filter_f32_gt(&t, col, thresh, out, cap); mu_col_table_swap_remove(&t, row); mu_col_table_destroy(&t);`
- **`mu_bench.h`**: `MU_BENCH(suite, name) { ... } MU_BENCH_MAIN()`; `MU_BENCH_EX(suite, name, ops)`; `MU_BENCH_DO_NOT_OPTIMIZE(x); MU_BENCH_BARRIER(); mu_bench_os_counters_now(&c);`
- **`mu_cpu.h`**: `uint64_t caps = mu_cpu_caps(); mu_cpu_info ci = mu_cpu_probe(); MU_CPU_TARGET("avx2,fma")` — **`mu_cpu_caps()` calls `mu_cpu_probe()` (CPUID/XGETBV) every call; cache the result once at startup**, never per element. Tag explicit kernels with `MU_CPU_TARGET(...)` and keep a scalar/SSE2 fallback.
