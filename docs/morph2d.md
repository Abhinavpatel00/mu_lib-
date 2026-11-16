# `mu_morph2d.h` — polygon-ring morphing

`mu_morph2d.h` prepares a pair of simple closed 2D polygon rings for smooth
pointwise animation. It follows the useful core idea of Flubber without an SVG
parser or JavaScript dependency: make the point counts match, normalize the
winding, align the cyclic starting point, then interpolate corresponding points.

```c
#include "mu/mu_morph2d.h"

mu_vec2 triangle[] = { {0,0}, {4,0}, {2,3} };
mu_vec2 square[]   = { {0,0}, {4,0}, {4,4}, {0,4} };
mu_morph2d morph = mu_morph2d_prepare(triangle, 3, square, 4);
mu_vec2 ring[4];

if (morph.count && mu_morph2d_eval(&morph, 0.5f, ring)) {
    /* draw ring: morph.count points */
}
mu_morph2d_free(&morph);
```

Preparation copies and cleans the rings, strips adjacent duplicate points and an
optional repeated closing point, rejects non-finite or zero-area inputs, and
normalizes both rings to counter-clockwise winding. It inserts points along
edges in the ring with fewer vertices, preserving the original polygon outline,
then cyclically shifts the target ring to minimize summed squared point distance.
The prepared object owns its paired buffers; input arrays may be released after
`prepare`. `eval` performs no allocations and clamps `t` to `[0,1]`; endpoints
copy the prepared rings exactly.

The alignment is a heuristic, not a semantic feature matcher. It works best for
simple, similarly oriented outlines; very different shapes can still twist or
fold during the transition. This first version supports one simple outer ring:
no SVG path parsing, holes, multiple contours, or self-intersection repair.
For many hundreds of vertices, cyclic alignment uses a deterministic coarse-to-
fine search; small rings are checked exhaustively.

## Gate

Run `make -C perf_test morph2d-test`. It checks differing vertex counts,
outline preservation, exact endpoints, cyclic alignment, winding normalization,
repeated closing points, invalid rings, clamping, and lifecycle behavior.
