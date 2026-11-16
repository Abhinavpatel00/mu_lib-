# `mu_ccd.h` — convex narrow-phase collision queries

`mu_ccd.h` provides an allocation-free GJK distance/intersection query and a
bounded EPA penetration estimate. It is a small mu-native support-mapping API,
inspired by the core algorithms in libccd; it is **not** an ABI-compatible or
feature-complete port. It does not provide broadphase, rigid-body simulation, or
continuous/time-of-impact collision detection.

```c
#include "mu/mu_ccd.h"

mu_ccd_sphere a = { {0,0,0}, 1.0f };
mu_ccd_sphere b = { {1.5f,0,0}, 1.0f };
mu_ccd_convex ca = { mu_ccd_support_sphere, &a };
mu_ccd_convex cb = { mu_ccd_support_sphere, &b };
mu_ccd_result hit;
mu_vec3 cached_direction = {0,0,0};

mu_ccd_status status = mu_ccd_query(&ca, &cb, NULL, cached_direction, &hit);
if (status == MU_CCD_INTERSECT) {
    /* hit.penetration ~ 0.5; hit.normal points from A toward B */
}
```

## Support maps

A convex object supplies `support(object, direction, point_out)`, returning its
world-space point farthest along the direction. Built-in callbacks cover spheres,
axis-aligned boxes, capsules, and point clouds (`mu_ccd_hull`). For oriented
boxes or transformed convex objects, implement a callback that transforms the
direction into local space, selects the local support point, then transforms it
back to world space.

`mu_ccd_gjk()` reports separated distance and closest witnesses. `mu_ccd_query()`
uses the same GJK result and runs EPA for an overlap when it can construct an
enclosing tetrahedron. EPA uses fixed-size work arrays—no per-query heap traffic.
Check `penetration_converged`: with curved support shapes or when the configured
workspace/iteration budget is reached, the reported penetration can be an
approximation. Touching or degenerate overlaps can have zero penetration and no
EPA result. Status may be `MU_CCD_INDETERMINATE` if GJK exhausts its iteration
budget; treat that as unknown, not as a guaranteed miss.

The optional `cached_direction` stores a useful search direction between related
queries, which can reduce GJK iterations for slowly moving pairs. Cache one per
pair and reset it when reusing the slot for unrelated objects. `mu_ccd_config`
controls iteration limits and world-space tolerance; `NULL` selects defaults.

## Scope and limitations

This is **narrow-phase convex-vs-convex** detection. For a concave model, use a
broadphase and test a convex decomposition (or its individual convex pieces).
A point-cloud hull callback computes support with a linear scan, so it is intended
for small hulls; large hulls should use an acceleration structure or caller-owned
cached support search. The fixed EPA workspace is bounded and configurable with
`MU_CCD_EPA_MAX_VERTICES`, `MU_CCD_EPA_MAX_FACES`, and
`MU_CCD_EPA_MAX_ITERATIONS` before including the header.

## Gate

Run `make -C perf_test ccd-test`. The tests cover separated/overlapping/touching
spheres, exact AABB penetration, capsule-sphere distance, point-cloud support,
witness points, and invalid callbacks.
