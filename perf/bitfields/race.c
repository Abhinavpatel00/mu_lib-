/* race.c — two threads update two *different* fields of one shared struct.
 *
 * C11 3.14 (memory location): adjacent non-zero-width bit-fields form a single
 * memory location, so updating two different bit-fields from two threads is a
 * data race. Two separate scalar fields are two distinct memory locations and
 * are race-free (ignoring false sharing, which is a performance issue only).
 *
 * Build:
 *   clang -std=c11 -O1 -g -fsanitize=thread -o race_tsan race.c
 * Run:
 *   ./race_tsan bits      # TSan reports a race
 *   ./race_tsan fields    # no race
 *   ./race_tsan maskword  # TSan reports a race (explicit mask shared as one word)
 */
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define ITERS 200000

struct BitRow { unsigned visible : 1; unsigned selected : 1; };
struct FieldRow { uint8_t visible; uint8_t selected; };
struct MaskRow { uint8_t flags; };

static struct BitRow g_bits;
static struct FieldRow g_fields;
static struct MaskRow g_mask;

static void *thr_bits_a(void *arg) {
    (void)arg;
    for (int i = 0; i < ITERS; i++) g_bits.visible = (unsigned)(i & 1);
    return NULL;
}
static void *thr_bits_b(void *arg) {
    (void)arg;
    for (int i = 0; i < ITERS; i++) g_bits.selected = (unsigned)(i & 1);
    return NULL;
}
static void *thr_fields_a(void *arg) {
    (void)arg;
    for (int i = 0; i < ITERS; i++) g_fields.visible = (uint8_t)(i & 1);
    return NULL;
}
static void *thr_fields_b(void *arg) {
    (void)arg;
    for (int i = 0; i < ITERS; i++) g_fields.selected = (uint8_t)(i & 1);
    return NULL;
}
static void *thr_mask_a(void *arg) {
    (void)arg;
    for (int i = 0; i < ITERS; i++) g_mask.flags |= 1u;
    return NULL;
}
static void *thr_mask_b(void *arg) {
    (void)arg;
    for (int i = 0; i < ITERS; i++) g_mask.flags |= 2u;
    return NULL;
}

static void run(const char *which, void *(*a)(void *), void *(*b)(void *)) {
    pthread_t ta, tb;
    memset(&g_bits, 0, sizeof(g_bits));
    memset(&g_fields, 0, sizeof(g_fields));
    memset(&g_mask, 0, sizeof(g_mask));
    printf("case %s: start\n", which);
    pthread_create(&ta, NULL, a, NULL);
    pthread_create(&tb, NULL, b, NULL);
    pthread_join(ta, NULL);
    pthread_join(tb, NULL);
    printf("case %s: done\n", which);
}

int main(int argc, char **argv) {
    const char *which = (argc > 1) ? argv[1] : "bits";
    if (strcmp(which, "bits") == 0) run("bits", thr_bits_a, thr_bits_b);
    else if (strcmp(which, "fields") == 0) run("fields", thr_fields_a, thr_fields_b);
    else if (strcmp(which, "maskword") == 0) run("maskword", thr_mask_a, thr_mask_b);
    else { fprintf(stderr, "usage: %s bits|fields|maskword\n", argv[0]); return 2; }
    return 0;
}
