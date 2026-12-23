# Performance & DOD Proof Suite Makefile
# Builds both original microbenchmarks and the 5 comprehensive DOD/SIMD/DS/MT proof suites.

CC       = gcc
CFLAGS   = -O3 -march=native -std=c11 -Wall -Wextra -Werror
INCLUDES = -I.. -I../mu

ORIG_TARGETS = card_bench poker_bench sched_bench
ST_PROOFS    = bench_memory_cache bench_branch_ilp_alu bench_simd_avx bench_highperf_ds bench_advanced_c_isa bench_mylib_upgrade
MT_PROOFS    = bench_multithreading_separate

all: $(ORIG_TARGETS) $(ST_PROOFS) $(MT_PROOFS)

card_bench: card_bench.c
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ $<

poker_bench: poker_bench.c
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ $<

sched_bench: sched_bench.c
	$(CC) $(CFLAGS) $(INCLUDES) -pthread -o $@ $<

bench_memory_cache: bench_memory_cache.c bench_common.h
	$(CC) $(CFLAGS) -o $@ bench_memory_cache.c

bench_branch_ilp_alu: bench_branch_ilp_alu.c bench_common.h
	$(CC) $(CFLAGS) -o $@ bench_branch_ilp_alu.c -lm

bench_simd_avx: bench_simd_avx.c bench_common.h
	$(CC) $(CFLAGS) -o $@ bench_simd_avx.c

bench_highperf_ds: bench_highperf_ds.c bench_common.h
	$(CC) $(CFLAGS) -o $@ bench_highperf_ds.c

bench_advanced_c_isa: bench_advanced_c_isa.c bench_common.h
	$(CC) $(CFLAGS) -o $@ bench_advanced_c_isa.c

bench_microarch: bench_microarch.c bench_common.h
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ bench_microarch.c

run-microarch: bench_microarch
	taskset -c 0 ./bench_microarch

bench_mylib_upgrade: bench_mylib_upgrade.c bench_common.h ../mu.c ../mu.h
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ bench_mylib_upgrade.c ../mu.c

bench_multithreading_separate: bench_multithreading_separate.c bench_common.h
	$(CC) $(CFLAGS) -pthread -o $@ bench_multithreading_separate.c

card_asm_dump.s: card_asm_dump.c
	$(CC) -O3 -march=native -std=c99 $(INCLUDES) -S -fverbose-asm -masm=intel -o $@ $<

run-proofs: $(ST_PROOFS)
	./bench_memory_cache
	./bench_branch_ilp_alu
	./bench_simd_avx
	./bench_highperf_ds
	./bench_advanced_c_isa
	./bench_mylib_upgrade

# ---------------------------------------------------------------------------
# mu_math.h: correctness gate + cglm comparison bench.
#
# CGLM_INC points at a cglm checkout (header-only). Both targets need it.
#   make -C perf_test math-test                      # gate only
#   make -C perf_test math-bench                     # full paired table + CSV
# ---------------------------------------------------------------------------
CGLM_INC ?= ../../cglm/include

math-test: test_math
	./test_math

alloc-stats-test: test_alloc_stats
	./test_alloc_stats

test_alloc_stats: test_alloc_stats.c ../mu/mu_alloc_stats.h
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ test_alloc_stats.c

blk-test: test_blk
	./test_blk

test_blk: test_blk.c ../mu/mu_blk.h ../mu/mu_debug_stomp.h ../mu/mu_vm.h
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ test_blk.c

scratch-test: test_scratch
	./test_scratch

test_scratch: test_scratch.c ../mu/mu_scratch.h ../mu/allocators.h
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ test_scratch.c

fast-math-test: test_fast_math
	./test_fast_math

test_fast_math: test_fast_math.c ../mu/mu_fast_math.h
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ test_fast_math.c -lm

fast-math-bench: bench_fast_math
	./bench_fast_math

bench_fast_math: bench_fast_math.c ../mu/mu_fast_math.h ../mu/mu_bench.h
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ bench_fast_math.c -lm

test_math: test_math.c ../mu/mu_math.h
	$(CC) $(CFLAGS) $(INCLUDES) -I$(CGLM_INC) -o $@ test_math.c -lm

# The math bench is measured, not proof-of-concept: it wants >=21 paired reps
# on one pinned core, so it is NOT part of run-proofs.
math-bench: bench_math
	./bench_math 0

bench_math: bench_math_vs_cglm.c ../mu/mu_math.h
	$(CC) $(CFLAGS) $(INCLUDES) -I$(CGLM_INC) -o $@ bench_math_vs_cglm.c -lm

run-mt-proofs: $(MT_PROOFS)
	./bench_multithreading_separate

# ---------------------------------------------------------------------------
# New-header gates and benchmarks (mu_bench, mu_log, mu_dlist, mu_skiplist,
# mu_scope_stack, and the cofactor normal transform).
# ---------------------------------------------------------------------------
DS_TESTS = test_skiplist test_scope_stack test_log test_bench test_wfc test_bignum

bignum-test: test_bignum
	./test_bignum

test_bignum: test_bignum.c ../mu/mu_bignum.h
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ test_bignum.c

test_wfc: test_wfc.c ../mu/ai/mu_wfc.h
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ test_wfc.c -lm

wfc-test: test_wfc
	./test_wfc

test_dod_phase3_5: test_dod_phase3_5.c ../mu.h ../mu.c ../mu/mu_particles.h ../mu/mu_slab_manager.h \
                   ../mu/mu_sorted_map.h ../mu/mu_hash_table.h ../mu/mu_sort.h ../mu/mu_simd.h \
                   ../mu/mu_bplus_tree.h ../mu/mu_stable_vec.h ../mu/mu_handle_pool.h \
                   ../mu/mu_columnar.h ../mu/mu_mmap_store.h ../mu/mu_parallel_scan.h \
                   ../mu/mu_mpmc_queue.h ../mu/mu_compress.h ../mu/mu_dbvh.h \
                   ../mu/mu_perfect_hash.h ../mu/mu_intern.h ../mu/mu_id_alloc.h ../mu/mu_profile.h \
                   ../mu/mu_timer_wheel.h ../mu/mu_string.h ../mu/mu_bitserial.h ../mu/mu_chunked_array.c \
                   ../mu/mu_csr.h ../mu/mu_spatial_hash.h ../mu/mu_sparse_bitset.h ../mu/mu_dag.h \
                   ../mu/mu_bvh.h ../mu/mu_loose_octree.h ../mu/mu_four_heap.h ../mu/mu_vdb_tree.h \
                   ../mu/mu_voxel_dag.h ../mu/mu_range_remap.h ../mu/mu_eytzinger.h ../mu/mu_bloom.h ../mu/mu_xor_filter.h
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ test_dod_phase3_5.c ../mu.c -lm -lpthread

dod-test: test_dod_phase3_5
	./test_dod_phase3_5

# ---------------------------------------------------------------------------
# mu/ai: the AI stack gate (utility, steering, senses, director, bandit,
# micro, goap, elo, replay, mood, playermodel, rhea).
# ---------------------------------------------------------------------------
test_ai: test_ai.c ../mu/ai/mu_utility.h ../mu/ai/mu_steering.h ../mu/ai/mu_senses.h \
         ../mu/ai/mu_director.h ../mu/ai/mu_bandit.h ../mu/ai/mu_micro.h \
         ../mu/ai/mu_goap.h ../mu/ai/mu_elo.h ../mu/ai/mu_replay.h \
         ../mu/ai/mu_mood.h ../mu/ai/mu_playermodel.h ../mu/ai/mu_rhea.h
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ test_ai.c -lm

ai-test: test_ai
	./test_ai

wfc-bench: bench_wfc.c ../mu/ai/mu_wfc.h
	$(CC) $(CFLAGS) $(INCLUDES) -o bench_wfc bench_wfc.c -lm
	./bench_wfc

ds-test: $(DS_TESTS)
	@for t in $(DS_TESTS); do ./$$t || exit 1; done

test_skiplist: test_skiplist.c ../mu/mu_skiplist.h
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ test_skiplist.c

test_scope_stack: test_scope_stack.c ../mu/mu_scope_stack.h
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ test_scope_stack.c

test_log: test_log.c ../mu/mu_log.h
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ test_log.c

test_bench: test_bench.c ../mu/mu_bench.h
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ test_bench.c -lm

# MU_OPAQUE / MU_SINK: -flto is the point of the gate. If the barrier is
# wrong, the keep-alive kernel loses its FP work under link-time optimization.
opaque-test: test_macros_opaque
	./test_macros_opaque

test_macros_opaque: test_macros_opaque.c ../mu/mu_macros.h
	$(CC) $(CFLAGS) -flto $(INCLUDES) -o $@ test_macros_opaque.c -lm
	@n=$$(objdump -d --no-show-raw-insn $@ | awk '/<mu_test_keep_alive>:/{f=1} f&&/^$$/{f=0} f' | grep -Ec 'v?fmadd|mulss|mulsd'); \
	echo "  asm: $$n FP ops in mu_test_keep_alive"; \
	test "$$n" -ge 8 || { echo "  FAIL: MU_OPAQUE/MU_SINK did not keep the work"; exit 1; }

turns-test: test_turns
	./test_turns

test_turns: test_turns.c ../mu/mu_math.h
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ test_turns.c -lm

cold-warm-bench: bench_cold_warm
	taskset -c 0 ./bench_cold_warm --mb=64 --runs=5

bench_cold_warm: bench_cold_warm.c ../mu/mu_bench.h ../mu/mu_macros.h
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ bench_cold_warm.c -lm

align-bench: bench_alignment
	taskset -c 0 ./bench_alignment --samples=21 --confidence=20

bench_alignment: bench_alignment.c ../mu/mu_bench.h ../mu/mu_macros.h
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ bench_alignment.c -lm

# The intrusive-vs-node benchmark wants a large working set and many paired
# reps, so it is not part of run-proofs: it is measured on a pinned core.
bench-intrusive: bench_intrusive.c ../mu/mu_dlist.h
	$(CC) $(CFLAGS) $(INCLUDES) -o bench_intrusive bench_intrusive.c -lm
	taskset -c 0 ./bench_intrusive 1048576

# Cofactor normal transform vs transpose(inverse(M)), via mu_bench.h.
bench-normals: bench_normals.c ../mu/mu_math.h ../mu/mu_bench.h
	$(CC) $(CFLAGS) $(INCLUDES) -o bench_normals bench_normals.c -lm
	taskset -c 0 ./bench_normals --samples=21 --confidence=6

# ---------------------------------------------------------------------------
# mu_shapes.h: correctness gate, generator/mesh-surgery benchmark, and the
# par_shapes.h comparison. PAR_SHAPES points at a par_shapes.h checkout (the
# header this one replaces); only the comparison target needs it.
# ---------------------------------------------------------------------------
PAR_SHAPES ?= ../../par_shapes.h

shapes-test: test_shapes
	./test_shapes

test_shapes: test_shapes.c ../mu/mu_shapes.h
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ test_shapes.c -lm

spline-test: test_spline
	./test_spline

test_spline: test_spline.c ../mu/mu_spline.h ../mu/mu_shapes.h
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ test_spline.c -lm

morph2d-test: test_morph2d
	./test_morph2d

test_morph2d: test_morph2d.c ../mu/mu_morph2d.h
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ test_morph2d.c -lm

ccd-test: test_ccd
	./test_ccd

test_ccd: test_ccd.c ../mu/mu_ccd.h
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ test_ccd.c -lm

grid-name-collision-test: test_grid_name_collision_tile_first test_grid_name_collision_hash_first
	./test_grid_name_collision_tile_first
	./test_grid_name_collision_hash_first

test_grid_name_collision_tile_first: test_grid_name_collision.c ../mu/mu_grid.h ../mu/mu_spatial_hash.h
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ test_grid_name_collision.c -lm

test_grid_name_collision_hash_first: test_grid_name_collision.c ../mu/mu_grid.h ../mu/mu_spatial_hash.h
	$(CC) $(CFLAGS) $(INCLUDES) -DMU_TEST_HASH_FIRST -o $@ test_grid_name_collision.c -lm

spatial-hash2-test: test_spatial_hash2
	./test_spatial_hash2

test_spatial_hash2: test_spatial_hash2.c ../mu/mu_spatial_hash.h
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ test_spatial_hash2.c -lm

spatial-hash3-test: test_spatial_hash3
	./test_spatial_hash3

test_spatial_hash3: test_spatial_hash3.c ../mu/mu_spatial_hash3.h ../mu/mu_geom.h
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ test_spatial_hash3.c -lm

spatial-test: test_spatial
	./test_spatial

test_spatial: test_spatial.c ../mu/mu_bvh.h ../mu/mu_spatial_grid3.h
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ test_spatial.c -lm

voxel-dag-test: test_voxel_dag
	./test_voxel_dag

test_voxel_dag: test_voxel_dag.c ../mu/mu_voxel_dag.h ../mu/mu_svo.h
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ test_voxel_dag.c

sdf-volume-test: test_sdf_volume
	./test_sdf_volume

test_sdf_volume: test_sdf_volume.c ../mu/mu_sdf_volume.h ../mu/mu_vdb_tree.h ../mu/mu_sparse_voxel_grid.h
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ test_sdf_volume.c -lm

svo-test: test_svo
	./test_svo

test_svo: test_svo.c ../mu/mu_svo.h ../mu/mu_sparse_voxel_grid.h
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ test_svo.c

loose-octree-test: test_loose_octree
	./test_loose_octree

test_loose_octree: test_loose_octree.c ../mu/mu_loose_octree.h ../mu/mu_geom.h
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ test_loose_octree.c -lm

rtree-test: test_rtree
	./test_rtree

test_rtree: test_rtree.c ../mu/mu_rtree.h ../mu/mu_geom.h
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ test_rtree.c -lm

kdtree-test: test_kdtree
	./test_kdtree

test_kdtree: test_kdtree.c ../mu/mu_kdtree.h ../mu/mu_geom_extra.h
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ test_kdtree.c -lm

geom-extra-test: test_geom_extra
	./test_geom_extra

test_geom_extra: test_geom_extra.c ../mu/mu_geom_extra.h ../mu/mu_geom.h
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ test_geom_extra.c -lm

sparse-voxel-test: test_sparse_voxel
	./test_sparse_voxel

test_sparse_voxel: test_sparse_voxel.c ../mu/mu_sparse_voxel_grid.h ../mu/mu_fast_codec.h
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ test_sparse_voxel.c

spatial-bench: bench_spatial
	taskset -c 0 ./bench_spatial --samples=61 --confidence=15

bench_spatial: bench_spatial.c ../mu/mu_bvh.h ../mu/mu_spatial_grid3.h ../mu/mu_spatial_hash3.h ../mu/mu_kdtree.h ../mu/mu_rtree.h ../mu/mu_loose_octree.h ../mu/mu_bench.h
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ bench_spatial.c -lm

# Wants >=21 samples on one pinned core: not part of run-proofs.
shapes-bench: bench_shapes
	taskset -c 0 ./bench_shapes --samples=21 --confidence=6

bench_shapes: bench_shapes.c ../mu/mu_shapes.h ../mu/mu_bench.h
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ bench_shapes.c -lm

# -Wno-unused-parameter: par_shapes.h has unused userdata params in its own
# parametric callbacks. It is upstream code; not ours to fix.
shapes-par: bench_shapes_vs_par
	@test -f $(PAR_SHAPES) || { echo "missing $(PAR_SHAPES); set PAR_SHAPES=<path to par_shapes.h>"; exit 1; }
	sh shapes_vs_par.sh

bench_shapes_vs_par: bench_shapes_vs_par.c ../mu/mu_shapes.h ../mu/mu_bench.h $(PAR_SHAPES)
	$(CC) $(CFLAGS) -Wno-unused-parameter $(INCLUDES) -I../.. -o $@ bench_shapes_vs_par.c -lm

# ---------------------------------------------------------------------------
# mu_easing.h: correctness gate, per-call/batch benchmark, and the
# par_easings.h comparison. PAR_EASINGS points at a par_easings.h checkout; the
# gate uses it for a parity section when it is there and skips it when it is not.
# ---------------------------------------------------------------------------
PAR_EASINGS ?= ../../par_easings.h
PAR_EASING_FLAGS = $(if $(wildcard $(PAR_EASINGS)),-DMU_EASING_WITH_PAR -I../..,)

easing-test: test_easing
	./test_easing

test_easing: test_easing.c ../mu/mu_easing.h $(wildcard $(PAR_EASINGS))
	$(CC) $(CFLAGS) $(INCLUDES) $(PAR_EASING_FLAGS) -o $@ test_easing.c -lm

# Wants >=21 samples on one pinned core: not part of run-proofs.
easing-bench: bench_easing
	taskset -c 0 ./bench_easing --samples=21 --confidence=6

bench_easing: bench_easing.c ../mu/mu_easing.h ../mu/mu_bench.h
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ bench_easing.c -lm

# -Wno-unused-parameter: par_easings.h's own helpers take unused (b, c, d)
# parameters. It is upstream code; not ours to fix.
easing-par: bench_easing_vs_par
	@test -f $(PAR_EASINGS) || { echo "missing $(PAR_EASINGS); set PAR_EASINGS=<path to par_easings.h>"; exit 1; }
	sh easing_vs_par.sh

bench_easing_vs_par: bench_easing_vs_par.c ../mu/mu_easing.h ../mu/mu_bench.h $(PAR_EASINGS)
	$(CC) $(CFLAGS) -Wno-unused-parameter $(INCLUDES) -I../.. -o $@ bench_easing_vs_par.c -lm

# ---------------------------------------------------------------------------
# mu_roguelike.h: correctness gate plus the algorithmic A/B benches. The
# baselines (the previous FOV, the previous FIFO distance field, the previous
# duplicate-push A*, the rejection-sampling room generator) live in
# bench_roguelike.c so both sides of every comparison are in one binary.
# ---------------------------------------------------------------------------
rogue-test: test_roguelike
	./test_roguelike

test_roguelike: test_roguelike.c ../mu/mu_roguelike.h
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ test_roguelike.c -lm

# Wants >=21 samples on one pinned core: not part of run-proofs.
rogue-bench: bench_roguelike
	taskset -c 0 ./bench_roguelike --samples=21 --confidence=6

bench_roguelike: bench_roguelike.c ../mu/mu_roguelike.h ../mu/mu_bench.h
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ bench_roguelike.c -lm


# ---------------------------------------------------------------------------
# The library has no third-party dependency, and every header stands alone.
#
# check_headers.sh fails if any mu/*.h includes cglm/glm, or if a header does
# not compile as the first include of an empty TU in C99, C11 and C++14. This is
# the gate that keeps the promise in docs/README.md honest.
# ---------------------------------------------------------------------------
headers-test:
	sh ./check_headers.sh

# ---------------------------------------------------------------------------
# mu/mu_audio.h: miniaudio-backed mixer correctness gate (headless, no device).
# Miniaudio is an opt-in dependency; fetch to third_party or set MINIAUDIO_DIR.
# ---------------------------------------------------------------------------
MINIAUDIO_DIR ?= ../third_party/miniaudio
# miniaudio v0.11.26 pinned commit (ABI compatibility is not guaranteed across versions).
MINIAUDIO_REV ?= 877ea4a7c2601c7b0f2a44e83dfac42e6470fea6

audio-test: test_audio
	./test_audio

audio-bench: bench_audio
	./bench_audio

bench_audio: bench_audio.c ../mu/mu_audio.h $(wildcard $(MINIAUDIO_DIR)/miniaudio.h)
	@test -f "$(MINIAUDIO_DIR)/miniaudio.h" || { echo "miniaudio.h missing; run 'make fetch-miniaudio' or set MINIAUDIO_DIR"; exit 2; }
	$(CC) $(CFLAGS) $(INCLUDES) -isystem $(MINIAUDIO_DIR) -o $@ bench_audio.c -lm -ldl -pthread

test_audio: test_audio.c ../mu/mu_audio.h $(wildcard $(MINIAUDIO_DIR)/miniaudio.h)
	@test -f "$(MINIAUDIO_DIR)/miniaudio.h" || { echo "miniaudio.h missing; run 'make fetch-miniaudio' or set MINIAUDIO_DIR"; exit 2; }
	$(CC) $(CFLAGS) $(INCLUDES) -isystem $(MINIAUDIO_DIR) -o $@ test_audio.c -lm -ldl -pthread

fetch-miniaudio:
	mkdir -p $(MINIAUDIO_DIR)
	curl -fL https://raw.githubusercontent.com/mackron/miniaudio/$(MINIAUDIO_REV)/miniaudio.h -o $(MINIAUDIO_DIR)/miniaudio.h

# ---------------------------------------------------------------------------
# mu_noise_math.h: correctness gate and per-family cost table.
#
# The gate covers range/finiteness, determinism, continuity across lattice
# cells, analytic derivatives vs central differences, and the identity cases
# (flow noise at angle 0 == simplex, cell falloff == F1 at high falloff).
# ---------------------------------------------------------------------------
noise-test: test_noise
	./test_noise

test_noise: test_noise.c ../mu/mu_noise_math.h ../mu/mu_math.h
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ test_noise.c -lm

# Wants >=21 samples on one pinned core: not part of run-proofs.
noise-bench: bench_noise
	taskset -c 0 ./bench_noise --samples=21 --confidence=6

bench_noise: bench_noise.c ../mu/mu_noise_math.h ../mu/mu_bench.h
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ bench_noise.c -lm

# ---------------------------------------------------------------------------
# mu_allocators.h: arena / pool / buddy gate. The byte-level owner map is the
# part that matters: it catches a block handed out twice, in any order.
# ---------------------------------------------------------------------------
alloc-test: test_allocators
	./test_allocators

test_allocators: test_allocators.c ../mu/allocators.h
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ test_allocators.c

# Wants >=21 samples on one pinned core: not part of run-proofs. Rows are in one
# binary so the O(1)-unlink / O(n)-scan pair is compiled identically.
#   make -C perf_test alloc-bench
#   make -C perf_test alloc-bench-big     # same source, 1024-entry freelists
# The leading '-' is deliberate: on this shared 2-vCPU guest several rows come
# back above mu_bench's CV cutoff (see PERF_ALLOCATORS.md, field 3), so the run
# exits non-zero even though every row printed. The CV column is the result.
alloc-bench: bench_allocators
	-taskset -c 0 ./bench_allocators --samples=21

bench_allocators: bench_allocators.c ../mu/allocators.h ../mu/mu_bench.h
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ bench_allocators.c -lm

alloc-bench-big: bench_allocators.c ../mu/allocators.h ../mu/mu_bench.h
	$(CC) $(CFLAGS) -DCHUNK=1024u $(INCLUDES) -o bench_allocators_big bench_allocators.c -lm
	-taskset -c 0 ./bench_allocators_big --filter=mergeburst --samples=21

# ---------------------------------------------------------------------------
# mu_time.h: calendar / ISO 8601 / duration gate, the mu_bench cost table, and
# the interleaved paired A/B that decides whether a difference is real.
#
# The gate is exhaustive rather than sampled where it can be: every day from
# 0000-01-01 to 9999-12-31 round-trips, every one of those days is formatted and
# compared against snprintf byte for byte, all 86 400 seconds of two days are
# formatted, and every fraction width 0..9 is checked against an independently
# computed truncation.
#
#   make -C perf_test time-test     # gate (8.18M checks, ~1 s)
#   make -C perf_test time-bench    # mu_bench table, 28 rows
#   make -C perf_test time-pairs    # interleaved A/B ratios (the trustworthy numbers)
# ---------------------------------------------------------------------------
time-test: test_time
	./test_time

test_time: test_time.c ../mu/mu_time.h ../mu/mu_macros.h
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ test_time.c

time-bench: bench_time
	-taskset -c 0 ./bench_time --samples=61

bench_time: bench_time.c ../mu/mu_time.h ../mu/mu_bench.h
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ bench_time.c -lm

# ---- networking (mu/mu_net.h): loopback host/guest gate ------------------
net-test: test_net
	./test_net

test_net: test_net.c ../mu/mu_net.h ../mu/mu_macros.h ../mu/mu_common.h
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ test_net.c

time-pairs: bench_time
	taskset -c 0 ./bench_time --pairs

clean:
	rm -f $(ORIG_TARGETS) $(ST_PROOFS) $(MT_PROOFS) card_asm_dump.s \
	      test_math bench_math results_math.csv test_fast_math bench_fast_math test_alloc_stats $(DS_TESTS) bench_intrusive bench_normals bench_wfc test_dod_phase3_5 \
	      test_shapes test_spline test_morph2d test_ccd test_spatial test_spatial_hash2 test_spatial_hash3 test_sparse_voxel test_geom_extra test_kdtree test_rtree test_loose_octree test_svo test_sdf_volume test_voxel_dag bench_spatial bench_shapes bench_shapes_vs_par test_easing bench_easing bench_easing_vs_par \
	      test_roguelike bench_roguelike test_noise bench_noise test_allocators \
      bench_allocators bench_allocators_big test_time bench_time test_net \
      test_offset test_offset_lookahead bench_offset bench_offset_ff bench_offset_la \
      test_fixed test_fixed_nolibm test_fixed_o0 test_fixed_o2 test_fixed_o3 bench_fixed \
      test_save test_save_nohw bench_save \
      test_macros_opaque test_turns bench_cold_warm bench_alignment

# ---- save format (mu/mu_save.h) -------------------------------------------
# The gate doubles as the adversarial test: truncation at every byte offset,
# a bit flipped in every byte, and a real roguelite save that has to resume
# into a bit-identical future. save-test-nohw builds the same gate without the
# SSE4.2 CRC and requires the identical digest, so the hardware path is proven
# to be an optimization and not a format change.

save-test: test_save
	./test_save

test_save: test_save.c ../mu/mu_save.h ../mu/mu_roguelike.h
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ test_save.c

save-test-nohw: test_save test_save_nohw
	@a=`./test_save --crc-hash`; b=`./test_save_nohw --crc-hash`; \
	echo "  SSE4.2 crc   $$a"; echo "  table crc    $$b"; \
	if [ "$$a" = "$$b" ]; then echo "PASSED: the crc is identical with and without the hardware path"; \
	else echo "FAILED: the hardware crc changed the format"; exit 1; fi
	./test_save_nohw | tail -1

test_save_nohw: test_save.c ../mu/mu_save.h ../mu/mu_roguelike.h
	$(CC) $(CFLAGS) $(INCLUDES) -DMU_SAVE_CRC_HW=0 -o $@ test_save.c

save-bench: bench_save
	./bench_save --samples=61

save-bytes: bench_save
	./bench_save --bytes

bench_save: bench_save.c ../mu/mu_save.h ../mu/mu_bench.h
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ bench_save.c -lm

# ---- fixed point (mu/mu_fixed.h) ------------------------------------------
# Three gates for three different claims: correctness/accuracy, "no libm" (a
# link with no -lm and no <math.h>), and determinism (the same digest of every
# output at three optimization levels).

fixed-test: test_fixed
	./test_fixed

test_fixed: test_fixed.c ../mu/mu_fixed.h ../mu/mu_macros.h
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ test_fixed.c -lm

fixed-nolibm: test_fixed_nolibm
	./test_fixed_nolibm
	@if nm test_fixed_nolibm | grep -qE ' U (sin|cos|atan|sqrt)'; then \
		echo "FAIL: mu_fixed pulled in a libm trig/sqrt symbol"; exit 1; \
	else echo "PASSED: no libm symbol references"; fi

test_fixed_nolibm: test_fixed.c ../mu/mu_fixed.h
	$(CC) $(CFLAGS) $(INCLUDES) -DMU_FIXED_LINK_ONLY -o $@ test_fixed.c

fixed-determinism: test_fixed_o0 test_fixed_o2 test_fixed_o3
	@h0=`./test_fixed_o0 --hash`; h2=`./test_fixed_o2 --hash`; h3=`./test_fixed_o3 --hash`; \
	echo "  -O0                $$h0"; echo "  -O2 -march=native  $$h2"; echo "  -O3                $$h3"; \
	if [ "$$h0" = "$$h2" ] && [ "$$h2" = "$$h3" ]; then \
		echo "PASSED: identical output at every optimization level"; \
	else echo "FAILED: optimization changed the result"; exit 1; fi

test_fixed_o0: test_fixed.c ../mu/mu_fixed.h
	$(CC) -O0 -std=c11 $(INCLUDES) -o $@ test_fixed.c -lm

test_fixed_o2: test_fixed.c ../mu/mu_fixed.h
	$(CC) -O2 -march=native -std=c11 $(INCLUDES) -o $@ test_fixed.c -lm

test_fixed_o3: test_fixed.c ../mu/mu_fixed.h
	$(CC) -O3 -std=c11 $(INCLUDES) -o $@ test_fixed.c -lm

fixed-bench: bench_fixed
	./bench_fixed --samples=61

bench_fixed: bench_fixed.c ../mu/mu_fixed.h ../mu/mu_bench.h
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ bench_fixed.c -lm

# ---- offset allocator (mu/mu_offset_allocator.{h,c}) ----------------------
# The gate is built with -DDEBUG so oa_debug_validate() is live and the library
# checks its own bins after every operation.

offset-test: test_offset
	./test_offset

test_offset: test_offset.c ../mu/mu_offset_allocator.c ../mu/mu_offset_allocator.h
	$(CC) $(CFLAGS) $(INCLUDES) -DDEBUG -o $@ test_offset.c ../mu/mu_offset_allocator.c

# Same source, the *rejected* arm: the alignment lookahead that measured no
# benefit and therefore ships off. It has to pass the same correctness gate,
# which is the point -- the knob changes selection costs, not correctness -- and
# the counters both arms print are the A/B evidence.
offset-test-la: test_offset_lookahead
	./test_offset_lookahead

test_offset_lookahead: test_offset.c ../mu/mu_offset_allocator.c ../mu/mu_offset_allocator.h
	$(CC) $(CFLAGS) $(INCLUDES) -DDEBUG -DOA_ALIGN_LOOKAHEAD=8u -o $@ test_offset.c ../mu/mu_offset_allocator.c

offset-bench: bench_offset
	./bench_offset --samples=31

bench_offset: bench_offset.c ../mu/mu_offset_allocator.c ../mu/mu_offset_allocator.h ../mu/mu_bench.h
	$(CC) $(CFLAGS) $(INCLUDES) -DOA_COUNT_STEPS -o $@ bench_offset.c ../mu/mu_offset_allocator.c -lm

# Both arms of the alignment-lookahead experiment: one source, identical flags,
# only the knob differs. Prints exact counts, so the comparison does not depend
# on the clock.
offset-ab:
	$(CC) $(CFLAGS) $(INCLUDES) -DOA_COUNT_STEPS -DOA_ALIGN_LOOKAHEAD=0u -o bench_offset_ff bench_offset.c ../mu/mu_offset_allocator.c -lm
	$(CC) $(CFLAGS) $(INCLUDES) -DOA_COUNT_STEPS -DOA_ALIGN_LOOKAHEAD=8u -o bench_offset_la bench_offset.c ../mu/mu_offset_allocator.c -lm
	./bench_offset_ff --counters
	./bench_offset_la --counters

.PHONY: all run-proofs run-mt-proofs dod-test math-test math-bench ds-test wfc-test wfc-bench bench-intrusive bench-normals \
        ai-test opaque-test turns-test cold-warm-bench align-bench \
        offset-test offset-test-la offset-bench offset-ab \
        fixed-test fixed-nolibm fixed-determinism fixed-bench \
        save-test save-test-nohw save-bench save-bytes \
        shapes-test spline-test morph2d-test ccd-test spatial-test spatial-hash2-test spatial-hash3-test sparse-voxel-test geom-extra-test kdtree-test rtree-test loose-octree-test svo-test voxel-dag-test sdf-volume-test spatial-bench shapes-bench shapes-par easing-test easing-bench easing-par \
        headers-test noise-test noise-bench alloc-test alloc-bench alloc-bench-big clean
