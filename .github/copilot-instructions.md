# Copilot instructions for `mylib`

## API and naming
- Keep public API names `mu_*` prefixed.
- Keep declarations and call sites mu-prefixed (`mu_*`), including bitset APIs.
- Prefer explicit, small functions over macro-heavy public APIs.
- Preserve existing naming and style unless a change is required.

## Compatibility
- Keep [mu.h](../mu.h) C99-compliant.
- Prefer C standard headers (`<stddef.h>`, `<stdint.h>`, `<stdbool.h>`, `<stdlib.h>`, `<string.h>`, `<stdio.h>`) and cglm in the public header 


## Code style
- Keep code clean and readable.
- Add short explanatory comments for non-obvious logic (especially bit math and memory layout).
- The code contract is `AGENTS.md`: §1 rules, §12.5 null checks and setup,
  §12.6 functions and APIs, §12.13 named constants. Follow it; do not restate
  it here.

## Testing
- For any new API behavior, add or update tests in [test.cpp](../test.cpp).
- Keep tests focused, deterministic, and simple to read.
- Validate observable behavior (set/reset/test, resize behavior, copies) rather than internal implementation details.
