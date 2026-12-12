/* test_turns.c -- correctness gate for the turns API in mu_math.h.
 *
 * Turns are only useful if wrapping, shortest-path deltas and the trig
 * conversions agree with the radian definitions. Ties and negative angles are
 * where the sign errors live, so they are the cases this file concentrates on.
 *
 * Build: make -C perf_test turns-test
 */
#include <stdio.h>
#include <math.h>

#include "mu_math.h"

static int g_checks;
static int g_fails;

static void check_close(const char *what, float got, float want, float tol)
{
    const float scale = fabsf(want) > 1.0f ? fabsf(want) : 1.0f;

    ++g_checks;
    if (fabsf(got - want) > tol * scale)
    {
        ++g_fails;
        printf("  FAIL %-38s got %.9g want %.9g\n", what, (double)got, (double)want);
    }
}

#define CHECK_CLOSE(what, got, want) check_close((what), (got), (want), 1e-6f)

int main(void)
{
    printf("mu_math turns gate\n");
    printf("----------------------------------------------------------\n");

    /* wrap: [0, 1) */
    CHECK_CLOSE("wrap(0)", mu_turn_wrap(0.0f), 0.0f);
    CHECK_CLOSE("wrap(0.25)", mu_turn_wrap(0.25f), 0.25f);
    CHECK_CLOSE("wrap(1)", mu_turn_wrap(1.0f), 0.0f);
    CHECK_CLOSE("wrap(-0.25)", mu_turn_wrap(-0.25f), 0.75f);
    CHECK_CLOSE("wrap(-1)", mu_turn_wrap(-1.0f), 0.0f);
    CHECK_CLOSE("wrap(2.75)", mu_turn_wrap(2.75f), 0.75f);
    CHECK_CLOSE("wrap(-2.25)", mu_turn_wrap(-2.25f), 0.75f);

    /* signed wrap: [-0.5, 0.5); ties go to -0.5 */
    CHECK_CLOSE("wrap_signed(0.25)", mu_turn_wrap_signed(0.25f), 0.25f);
    CHECK_CLOSE("wrap_signed(0.75)", mu_turn_wrap_signed(0.75f), -0.25f);
    CHECK_CLOSE("wrap_signed(1)", mu_turn_wrap_signed(1.0f), 0.0f);
    CHECK_CLOSE("wrap_signed(0.5) tie", mu_turn_wrap_signed(0.5f), -0.5f);
    CHECK_CLOSE("wrap_signed(-0.5)", mu_turn_wrap_signed(-0.5f), -0.5f);
    CHECK_CLOSE("wrap_signed(-0.75)", mu_turn_wrap_signed(-0.75f), 0.25f);

    /* delta: shortest rotation, signed */
    CHECK_CLOSE("delta(0.9, 0.1)", mu_turn_delta(0.9f, 0.1f), 0.2f);
    CHECK_CLOSE("delta(0.1, 0.9)", mu_turn_delta(0.1f, 0.9f), -0.2f);
    CHECK_CLOSE("delta(0.25, 0.25)", mu_turn_delta(0.25f, 0.25f), 0.0f);
    CHECK_CLOSE("delta(0, 0.75)", mu_turn_delta(0.0f, 0.75f), -0.25f);
    CHECK_CLOSE("delta(0, 0.5) tie", mu_turn_delta(0.0f, 0.5f), -0.5f);

    /* lerp follows the short arc and returns [0, 1) */
    CHECK_CLOSE("lerp(0.9, 0.1, 0.5)", mu_turn_lerp(0.9f, 0.1f, 0.5f), 0.0f);
    CHECK_CLOSE("lerp(0, 0.25, 0.5)", mu_turn_lerp(0.0f, 0.25f, 0.5f), 0.125f);
    CHECK_CLOSE("lerp(t=0)", mu_turn_lerp(0.2f, 0.6f, 0.0f), 0.2f);
    CHECK_CLOSE("lerp(t=1)", mu_turn_lerp(0.2f, 0.6f, 1.0f), 0.6f);

    /* radians <-> turns */
    CHECK_CLOSE("turns_to_radians(0.25)", mu_turns_to_radians(0.25f), (float)(MU_MATH_TURN_TAU * 0.25f));
    CHECK_CLOSE("radians_to_turns(pi/2)", mu_radians_to_turns(1.5707963267948966f), 0.25f);
    CHECK_CLOSE("roundtrip 0.375",
                mu_radians_to_turns(mu_turns_to_radians(0.375f)), 0.375f);

    /* trig: same value as the radian call, and periodic in turns */
    {
        static const float ts[] = { -1.0f, -0.3f, 0.0f, 0.1f, 0.25f, 0.5f, 0.75f, 2.0f };
        size_t i;

        for (i = 0; i < sizeof(ts) / sizeof(ts[0]); ++i)
        {
            const float t = ts[i];

            check_close("sin_turns", mu_sin_turns(t), sinf(t * MU_MATH_TURN_TAU), 1e-5f);
            check_close("cos_turns", mu_cos_turns(t), cosf(t * MU_MATH_TURN_TAU), 1e-5f);
            check_close("sin_turns(t+1)", mu_sin_turns(t + 1.0f), mu_sin_turns(t), 1e-5f);
            check_close("cos_turns(t+1)", mu_cos_turns(t + 1.0f), mu_cos_turns(t), 1e-5f);
        }
    }

    /* atan2 in turns, all four quadrants and the axes */
    {
        static const float dirs[][2] = {
            { 1.0f, 0.0f }, { 0.0f, 1.0f }, { -1.0f, 0.0f }, { 0.0f, -1.0f },
            { 1.0f, 1.0f }, { -1.0f, 1.0f }, { -1.0f, -1.0f }, { 1.0f, -1.0f }
        };
        size_t i;

        for (i = 0; i < sizeof(dirs) / sizeof(dirs[0]); ++i)
            check_close("atan2_turns", mu_atan2_turns(dirs[i][1], dirs[i][0]),
                        atan2f(dirs[i][1], dirs[i][0]) * MU_MATH_TURN_INV_TAU, 1e-6f);
    }

    printf("----------------------------------------------------------\n");
    printf("%s: %d checks, %d failures\n", g_fails ? "FAILED" : "PASSED", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
