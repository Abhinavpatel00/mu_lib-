#pragma once

/*
 * mu.h — umbrella header for the core `mu` library.
 *
 * All macros are provided by mu_macros.h. Override any MU_* macro before
 * including this header to redirect allocation, assertions, etc.
 */

/* Legacy lowercase override names: map user-defined mu_* to MU_* before
 * mu_macros.h defaults them, and keep alias macros when only MU_* is set. */
#if defined(mu_malloc) && !defined(MU_MALLOC)
#  define MU_MALLOC mu_malloc
#endif
#if defined(mu_calloc) && !defined(MU_CALLOC)
#  define MU_CALLOC mu_calloc
#endif
#if defined(mu_realloc) && !defined(MU_REALLOC)
#  define MU_REALLOC mu_realloc
#endif
#if defined(mu_free) && !defined(MU_FREE)
#  define MU_FREE mu_free
#endif

#include "mu/mu_macros.h"

#ifndef mu_malloc
#  define mu_malloc MU_MALLOC
#endif
#ifndef mu_calloc
#  define mu_calloc MU_CALLOC
#endif
#ifndef mu_realloc
#  define mu_realloc MU_REALLOC
#endif
#ifndef mu_free
#  define mu_free MU_FREE
#endif

#include "mu/mu_common.h"
#include "mu/mu_cpu.h"
#include "mu/mu_debug_break.h"
#include "mu/mu_allocators.h"
#include "mu/mu_alloc_stats.h"
#include "mu/mu_blk.h"
#include "mu/mu_debug_stomp.h"
#include "mu/mu_scratch.h"
#include "mu/mu_array.h"
#include "mu/mu_bitpacking.h"
#include "mu/mu_bitset.h"
#include "mu/mu_hier_bitset.h"
#include "mu/mu_chunked_bitset.h"
#include "mu/mu_bloom.h"
#include "mu/mu_bulk_storage.h"
#include "mu/mu_chunked_array.h"
#include "mu/mu_hash_table.h"
#include "mu/mu_perfect_hash.h"
#include "mu/mu_id_pool.h"
#include "mu/mu_length_index.h"
#include "mu/mu_multi_index.h"
#include "mu/mu_pcg.h"
#include "mu/mu_shader_noise.h"
#include "mu/mu_perf.h"
#include "mu/mu_spatial_array.h"
#include "mu/mu_span.h"
#include "mu/mu_sparse_set.h"
#include "mu/mu_sparse_array.h"
#include "mu/mu_worklist.h"
#include "mu/mu_slab.h"
#include "mu/mu_deferred_free.h"
#include "mu/mu_rb_tree.h"
#include "mu/mu_slab_manager.h"
#include "mu/mu_id_alloc.h"
#include "mu/mu_sparse_bitset.h"
#include "mu/mu_dag.h"
#include "mu/mu_range_remap.h"
#include "mu/mu_string.h"
#include "mu/mu_sort.h"
#include "mu/mu_simd.h"
#include "mu/mu_swiss_map.h"
#include "mu/mu_eytzinger.h"
#include "mu/mu_xor_filter.h"
#include "mu/mu_four_heap.h"
#include "mu/mu_timer_wheel.h"
#include "mu/mu_net.h" /* POSIX LAN networking (Linux/Android), poll-based */
#include "mu/mu_fast_codec.h"
#include "mu/mu_bplus_tree.h"
#include "mu/mu_stable_vec.h"
#include "mu/mu_handle_pool.h"
#include "mu/mu_columnar.h"
#include "mu/mu_compress.h"
#include "mu/mu_dbvh.h"
#include "mu/mu_math.h"
#include "mu/mu_fast_math.h"
#include "mu/mu_dlist.h"
#include "mu/mu_skiplist.h"
#include "mu/mu_shapes.h"
#include "mu/mu_spline.h"
#include "mu/mu_morph2d.h"
#include "mu/mu_geom.h"
#include "mu/mu_geom_extra.h"
#include "mu/mu_spatial_hash.h"
#include "mu/mu_bvh.h"
#include "mu/mu_kdtree.h"
#include "mu/mu_rtree.h"
#include "mu/mu_loose_octree.h"
#include "mu/mu_spatial_grid3.h"
#include "mu/mu_spatial_hash3.h"
#include "mu/mu_sparse_voxel_grid.h"
#include "mu/mu_svo.h"
#include "mu/mu_voxel_dag.h"
#include "mu/mu_sdf_volume.h"
#include "mu/mu_vdb_tree.h"
#include "mu/mu_ccd.h"
#include "mu/mu_camera.h"
#include "mu/mu_easing.h"
#include "mu/mu_particles.h"
#include "mu/mu_toposort.h"
#include "mu/ai/mu_behavior.h"
#include "mu/ai/mu_blackboard.h"
#include "mu/mu_stats.h"
#include "mu/mu_small_vec.h"
#include "mu/mu_sync.h"
#include "mu/mu_scope_stack.h"
#include "mu/mu_time.h"
#include "mu/mu_fixed.h"
#include "mu/mu_bignum.h"
#include "mu/mu_save.h"
#include "mu/mu_log.h"
#include "mu/mu_input.h"
#include "mu/mu_files.h"
#include "mu/mu_grid.h"
#include "mu/mu_timeline.h"
#include "mu/ai/mu_influence.h"
#include "mu/ai/mu_mcts.h"
#include "mu/ai/mu_htn.h"
#include "mu/ai/mu_production.h"
#include "mu/ai/mu_petri.h"
#include "mu/ai/mu_ngram.h"
#include "mu/ai/mu_genetic.h"
#include "mu/ai/mu_possibility.h"
#include "mu/mu_constraint.h"
#include "mu/ai/mu_stochastic_grammar.h"
#include "mu/ai/mu_lsystem.h"
#include "mu/ai/mu_utility.h"
#include "mu/ai/mu_steering.h"
#include "mu/ai/mu_senses.h"
#include "mu/ai/mu_director.h"
#include "mu/ai/mu_bandit.h"
#include "mu/ai/mu_micro.h"
#include "mu/ai/mu_goap.h"
#include "mu/ai/mu_elo.h"
#include "mu/ai/mu_replay.h"
#include "mu/ai/mu_mood.h"
#include "mu/ai/mu_playermodel.h"
#include "mu/ai/mu_rhea.h"
#include "mu/mu_reaction_diffusion.h"
#include "mu/mu_sci.h"
#include "mu/mu_econ.h"
#include "mu/mu_mod.h"
#include "mu/mu_offline.h"
#include "mu/mu_daily_seed.h"
#include "mu/mu_retention.h"
#include "mu/mu_telemetry.h"
#include "mu/mu_dda.h"
#include "mu/mu_pacer.h"
#include "mu/mu_job_board.h"
#include "mu/mu_loot.h"
#include "mu/mu_path2d.h"
#include "mu/mu_popup.h"
#include "mu/mu_draw2d.h"

/* mu/mu_bench.h is deliberately NOT in the umbrella: it defines a benchmark
 * registry and a main(), so it belongs in exactly one translation unit of a
 * benchmark binary, not in every file that includes mu.h. */

/* mu/mu_rand.h is intentionally not part of the umbrella; include it directly
   if you want its competing RNG alongside mu_pcg32. */


