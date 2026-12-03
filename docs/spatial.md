# Spatial data structures

This spatial suite extends existing 3D geometry in `mu_geom.h` with 2D AABB/ray
queries, planes, frustum tests, sphere/AABB distances and floor-based cell
mapping in `mu_geom_extra.h`. Existing Morton encoders remain in
`mu_fast_codec.h`. It adds a static 3D AABB BVH, a dense 3D point uniform grid,
a sparse 3D point hash grid, and sparse occupancy bricks. These do not replace
the existing 2D `mu_spatial_hash2` CSR grid, chunked 2D tile grid, or growable
3D spatial array.

## Geometry primitives

`mu/mu_geom.h` supplies AABB3, Ray3, Sphere, Capsule and core 3D ray queries.
`mu/mu_geom_extra.h` adds AABB2, Ray2, Circle2, Plane3 and Frustum3 operations,
squared distances, and world-to-cell mapping. Plane equations are
`dot(normal, point) + d = 0`; frustum normals point inward and inside is the
non-negative half-space. `mu_point_to_cell2/3` use mathematical floor, including
for negative world positions. Existing 3D Morton coding is in
`mu/mu_fast_codec.h`.

## Static AABB BVH

Include `mu/mu_bvh.h` (also exported through `mu.h`). Initialize with
`mu_bvh_init`, build using `mu_bvh_build(&bvh, bounds, count, leaf_size)`, and
release owned storage with `mu_bvh_destroy`. Input `mu_aabb` storage is borrowed:
it must stay alive and unchanged while the BVH is queried. Rebuild after any
bounds change. The builder uses binned surface-area heuristics; leaf size zero
selects the default. Nodes are flattened 32-byte records; queries allocate no
memory.

`mu_bvh_query_aabb` writes overlapping primitive IDs and returns the total
number matched. Pass an optional `int *overflow` to detect truncation when the
output capacity is too small. `mu_bvh_query_ray` returns the closest primitive
AABB hit, with `t` in the ray's parameterization (it is distance only for a
unit direction). Rays beginning inside a bound report `t = 0`. This index is
static; it is not a dynamic tree and does not perform triangle intersection.

## 2D point CSR grid

`mu/mu_spatial_hash.h` uses the `mu_spatial_hash2_*` namespace and builds a
dense 2D CSR uniform grid from borrowed SoA positions for radius queries.
`mu/mu_grid.h` independently owns `mu_grid_*` for chunked tiles. No compatibility
macros alias spatial-hash names into the tile-grid namespace, so both headers
can coexist in either include order. Migration: replace old spatial-hash
`mu_grid_*` calls with `mu_spatial_hash2_*`; tile-grid `mu_grid_*` calls stay
unchanged. (The distinct 3D sparse hash grid is documented below.) A
compile-and-runtime regression gate includes both headers in each possible
order: `make -C perf_test grid-name-collision-test`.

## 3D point grid

Include `mu/mu_spatial_grid3.h` (also exported through `mu.h`). The grid is built
from three borrowed coordinate arrays (SoA):

```c
mu_spatial_grid3 grid;
mu_spatial_grid3_init(&grid);
if (!mu_spatial_grid3_build(&grid, xs, ys, zs, point_count, cell_size)) {
    /* Invalid input, allocation failure, or dense-cell budget exceeded. */
}
```

It uses a flat dense cell index and CSR (`offsets` + `items`) storage, so the
build performs two passes and queries traverse contiguous cell membership. Each
point is stored in exactly one cell. `mu_spatial_grid3_query_aabb` checks exact
point coordinates after enumerating candidate cells, so results have no false
positives or duplicate IDs. Its return value is the total match count; the
optional overflow flag indicates that the caller's output buffer was too small.
`mu_spatial_grid3_cell` returns a flat cell index or
`MU_SPATIAL_GRID3_NONE` for invalid/outside coordinates. Cell ranges are
available through `mu_spatial_grid3_cell_begin/end`.

This implementation has a fixed upper budget of `MU_SPATIAL_GRID3_MAX_CELLS`
(default 1,048,576) for the dense offset array. A failed build leaves the object
empty. Coordinates are borrowed and must remain alive and unchanged until the
grid is destroyed or rebuilt. Call `mu_spatial_grid3_destroy` to release owned
CSR buffers.

## Sparse 3D point hash grid

`mu/mu_spatial_hash3.h` maps signed integer cell coordinates to occupied CSR
ranges through a flat open-address table. It stores only occupied cells, unlike
the dense uniform grid, while each point still belongs to exactly one cell.
AABB range query enumerates overlapped cells, exact-filters point coordinates,
and returns unique point IDs. Its bounded enumeration limit is
`MU_SPATIAL_HASH3_MAX_QUERY_CELLS`; exceeding it sets the overflow flag and
returns no partial query result. Build inputs are borrowed SoA arrays.
Validate with `make -C perf_test spatial-hash3-test`.

## Validation

Run `make -C perf_test spatial-test` for the BVH and dense-grid checks. The full
spatial correctness suite is:

```sh
make -C perf_test geom-extra-test spatial-test spatial-hash2-test spatial-hash3-test \\
  kdtree-test rtree-test loose-octree-test sparse-voxel-test svo-test \\
  voxel-dag-test sdf-volume-test
```

The gates compare range and nearest queries against brute force and cover
uniqueness, output truncation, negative coordinates, invalid spans, hierarchy
parity, and background/interpolation behavior.

## Static point KD-tree and AABB R-tree

`mu/mu_kdtree.h` bulk-builds a median-balanced point tree from three borrowed
SoA coordinate arrays. It provides AABB range queries and exact nearest-point
queries; the point arrays must remain alive and unchanged until destroy or
rebuild. `mu/mu_rtree.h` bulk-loads AABBs in quantized Morton centroid order,
groups them into fanout-8 flat nodes, and provides overlap queries. Its source
bounds are borrowed; nodes and the item permutation are owned. Both return exact
results after pruning, allocate nothing during queries, and report truncation
through an optional overflow output for range queries.

Run `make -C perf_test kdtree-test rtree-test` to compare range and nearest
results with brute force.

## Loose octree

`mu/mu_loose_octree.h` builds a static loose octree over AABBs. Each object is
assigned by center to at most one child, and descends only when its full bounds
fit within that child's expanded loose bounds; otherwise it remains in the
parent's contiguous resident-ID span. This keeps objects unique while allowing
looser placement. Build accepts a looseness factor from 1.0 to 2.0 (1.5 is a
common choice) and a leaf-size hint. Queries traverse intersecting loose bounds
and then test resident object bounds exactly. Input bounds are borrowed.

Run `make -C perf_test loose-octree-test` to check uniqueness, exact range
results, and output truncation against brute force.

## Sparse voxel occupancy bricks

`mu/mu_sparse_voxel_grid.h` stores immutable occupancy as non-empty 8×8×8
bricks. Build from signed integer voxel coordinates (three SoA `int32_t` arrays)
with `mu_sparse_voxel_grid3_build`; duplicate coordinates are collapsed. The
builder translates the occupied bounds to a brick-relative 10-bit-per-axis
Morton domain, radix-sorts packed key/local-bit records, then reduces them into
strictly sorted Morton brick keys and eight `uint64_t` occupancy words per
brick. This avoids per-voxel allocation and pointer chasing. The final form is
fully owned and supports point membership via binary search plus one bit test.

A brick axis may span at most 1,024 bricks (8,192 voxels). Inputs outside this
span fail the build and leave the grid empty. Empty input is valid. Use
`mu_sparse_voxel_grid3_contains` for a point query and
`mu_sparse_voxel_grid3_count` for the unique occupied-voxel count. This is a
static occupancy store; the SVO and DAG forms are described below.

Run `make -C perf_test sparse-voxel-test` for duplicate reduction, signed
coordinates, brick boundaries, Morton key order, invalid span, and safe
out-of-range queries.

`mu/mu_svo.h` builds a static sparse voxel octree over those brick masks. Its
10 levels address the 10-bit-per-axis brick Morton domain; each node stores an
8-bit child mask and a base into a contiguous sibling range, while leaf ranges
refer directly to compact brick occupancy masks. It supports exact voxel tests
and coarse region occupancy tests. Build copies the brick masks, so the SVO
lifetime is independent of its input occupancy grid. Validate with
`make -C perf_test svo-test`.

`mu/mu_voxel_dag.h` hash-conses identical occupancy tile masks and identical
same-depth octree subtrees into shared arrays, providing a static DAG form. Build
from an SVO and query via shared child IDs; storage is immutable.
`make -C perf_test voxel-dag-test` checks membership parity and tile sharing on
repeated patterns.

`mu/mu_sdf_volume.h` stores caller-provided scalar/SDF values in immutable
Morton-sorted 8^3 bricks. Missing bricks return a configured background value;
integer lookup and trilinear lattice/world-space sampling allocate nothing.
Build rejects duplicate active brick coordinates and non-finite sample payloads.
Voxel spacing and world origin are explicit. `mu/mu_vdb_tree.h` can build a
flat 8-way hierarchy from this volume for bounded-depth sparse lookups; it
copies payloads and preserves the background value. This is a VDB-style
library-native tree, not OpenVDB-compatible storage or a mesher. Run
`make -C perf_test sdf-volume-test` for dense-brick vs tree parity checks.

## Dynamic AABB BVH (`mu/mu_dbvh.h`)

For moving entities and dynamic broadphase without full O(N log N) rebuilds,
`mu/mu_dbvh.h` (in `mu.h`) maintains a pooled array of 64-byte fattened-AABB
nodes (`mu_dbvh`). `mu_dbvh_move` skips re-insertion whenever an object stays
within its fattened bounds and updates tree structure via SAH best-sibling
search and AVL height rotations when breached. Supports `mu_dbvh_query_aabb`,
front-to-back `mu_dbvh_query_ray`, and `mu_dbvh_query_pairs`.

## Focused query benchmark

Run `make -C perf_test spatial-bench` to compare the broadphase indexes with
linear scans on the same deterministic 2,048-item / 128-AABB-query workload.
The latest cache-resident run on an Intel Xeon Processor @ 2.60 GHz VM (2 vCPUs
sharing one core, pinned to CPU 0; GCC 14.2.0,
`-O3 -march=native -std=c11`) reported:

| Query | Baseline median | Indexed median | Indexed 99% CI | CV |
|---|---:|---:|---:|---:|
| AABB overlap, brute force → BVH | 2.994 us | 100.116 ns | +/-6.80% | 18.0% |
| AABB overlap, brute force → R-tree | 2.994 us | 332.153 ns | +/-0.95% | 2.5% |
| AABB overlap, brute force → loose octree | 2.994 us | 410.420 ns | +/-1.51% | 4.0% |
| Point range, brute force → dense grid | 2.768 us | 51.090 ns | +/-5.66% | 15.0% |
| Point range, brute force → sparse hash | 2.768 us | 140.562 ns | +/-1.11% | 2.9% |
| Point range, brute force → KD-tree | 2.768 us | 87.755 ns | +/-2.70% | 7.1% |
| Nearest point, brute force → KD-tree | 3.162 us | 177.589 ns | +/-0.96% | 2.5% |

These are measured implementation comparisons for one synthetic, small,
cache-resident workload—not universal speedup claims. The run used 61 samples
with a 15% CI stability cutoff; BVH and dense-grid CVs show the VM noise. Actual
frequency/turbo and SMT sibling activity were not controlled. Re-run on target
workloads and hardware before choosing an index or tuning it. The benchmark
source is `perf_test/bench_spatial.c`.
