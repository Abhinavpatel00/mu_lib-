#ifdef MU_TEST_HASH_FIRST
#include "../mu/mu_spatial_hash.h"
#include "../mu/mu_grid.h"
#else
#include "../mu/mu_grid.h"
#include "../mu/mu_spatial_hash.h"
#endif

#include <assert.h>
#include <stdio.h>

#ifdef mu_grid_init
#error "mu_spatial_hash.h must not macro-alias its API into mu_grid_*"
#endif

int main(void)
{
    mu_grid tiles;
    assert(mu_grid_init(&tiles, 16u, 16u, 4u));
    assert(mu_grid_set(&tiles, 3, 5, 17u));
    assert(mu_grid_get(&tiles, 3, 5) == 17u);
    assert(mu_grid_get(&tiles, 4, 5) == 0u);
    mu_grid_destroy(&tiles);

    float xs[] = { -1.0f, 0.0f, 1.0f, 8.0f };
    float ys[] = {  0.0f, 0.0f, 0.0f, 8.0f };
    uint32_t ids[4];
    mu_spatial_hash2 hash;
    mu_spatial_hash2_init(&hash);
    assert(mu_spatial_hash2_build(&hash, xs, ys, 4u, 1.0f));
    assert(mu_spatial_hash2_count(&hash) == 4u);
    assert(mu_spatial_hash2_query(&hash, xs, ys, 0.0f, 0.0f, 1.0f, ids, 4u) == 3u);
    mu_spatial_hash2_destroy(&hash);
    puts("grid/spatial-hash namespace test: PASS");
    return 0;
}
