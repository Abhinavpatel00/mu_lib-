# `mu_spline.h` — curve evaluation for procedural paths

`mu_spline.h` is a single-header C99 spline utility built on `mu_math.h`. It
borrows its control-point array, allocates nothing during evaluation, and offers
arc-length resampling for evenly spaced geometry or animation samples.

```c
#include "mu/mu_spline.h"
#include "mu/mu_shapes.h"  /* optional: spline-to-mesh integration */

mu_vec3 points[] = { {0,0,0}, {1,2,0}, {3,2,1}, {4,0,1} };
mu_spline curve = { points, 4, MU_SPLINE_BEZIER, 0 };
mu_vec3 p, tangent;
mu_spline_eval(&curve, 0.5f, p);
mu_spline_tangent(&curve, 0.5f, tangent);  /* derivative w.r.t. t */
```

## Curve types

- **Cubic Bezier:** the control-point count must be `3*n + 1`; every consecutive
  group of four shares its endpoint with the next segment. The derivative is
  analytic, and `t` is distributed uniformly among segments.
- **Centripetal Catmull-Rom:** each control point is interpolated. Chord-length
  knot intervals use alpha = 0.5, reducing the loops and cusps that uniform
  Catmull-Rom can create when control points are unevenly spaced. Open endpoints
  use extrapolated neighbours; setting `closed` wraps the control-point array.

Both types clamp `t` to `[0,1]` when open. A closed Catmull-Rom curve wraps its
control-point array; a closed Bezier curve must repeat its first endpoint as its
last. Both wrap `t`, so `t=1` and `t=0` evaluate to the same point.
`mu_spline_valid()` checks the control-point layout, closure and finite
coordinates; `eval` / `tangent` return zero for an invalid descriptor.

## Sampling and procedural geometry

```c
mu_vec3 path[64];
mu_spline_resample(&curve, path, 64, 32); /* 32 lookup steps per segment */
mu_shape mesh = mu_shape_spline_tube(&curve, 64, 32, 0.08f, 10, 1);
/* mesh owns its arrays */
mu_shape_free(&mesh);
```

`mu_spline_sample()` uses uniform parameter steps. `mu_spline_resample()` builds
a dense temporary polyline and interpolates at equal cumulative distances; its
`steps_per_segment` setting controls the approximation quality (16–64 is a
good starting point). Open curves include both endpoints. Closed curves omit a
duplicate final point, making them suitable for a closed sweep (closed Bezier
endpoints must match).
Arc-length resampling is approximate: increase the lookup density for highly
curved paths.

`mu_shape_spline_tube()` connects that resampling to the existing
rotation-minimizing-frame tube generator in `mu_shapes.h`; it produces more
evenly spaced rings than sweeping uniform parameter samples directly. It
returns an empty `mu_shape` for invalid input or allocation failure. Closed
curves generate uncapped loops; open curves can be capped.

## Gate

Run `make -C perf_test spline-test`. The gate covers Bezier endpoints and
midpoint, analytic tangent, Catmull-Rom endpoint continuity, equal-distance
sampling, closed-loop semantics, invalid descriptors, and validation of the
spline-generated tube mesh.
