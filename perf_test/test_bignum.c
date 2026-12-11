/* test_bignum.c -- gate for mu/mu_bignum.h
 *
 * The value type is deliberately fixed-capacity, so the gate checks the two
 * places fixed capacity usually goes wrong: carries that cross a limb and
 * overflow that must saturate instead of wrapping. Decimal output is checked
 * against known literals (2^100, 10^30, UINT64_MAX+1) and the short form is
 * checked at every suffix boundary, because "100K" turning into "1K" is the
 * kind of bug a human notices before a compiler does.
 *
 * make -C perf_test bignum-test
 */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "mu_bignum.h"

static int g_checks;
static int g_fails;

static void check(int cond, const char* what) {
	++g_checks;
	if (!cond) {
		++g_fails;
		if (g_fails <= 30)
			printf("  FAIL %s\n", what);
	}
}

static void check_dec(const mu_bignum* a, const char* want, const char* what) {
	char got[MU_BIGNUM_DEC_CAP];
	mu_bignum_to_dec(a, got, sizeof got);
	if (strcmp(got, want) != 0) {
		++g_checks;
		++g_fails;
		if (g_fails <= 30)
			printf("  FAIL %s: got %s want %s\n", what, got, want);
	} else {
		++g_checks;
	}
}

static void check_short(uint64_t v, const char* want, const char* what) {
	mu_bignum a;
	char got[32];
	mu_bignum_from_u64(&a, v);
	mu_bignum_to_short(&a, got, sizeof got);
	if (strcmp(got, want) != 0) {
		++g_checks;
		++g_fails;
		if (g_fails <= 30)
			printf("  FAIL %s: got %s want %s\n", what, got, want);
	} else {
		++g_checks;
	}
}

static void test_u64_roundtrip(void) {
	static const uint64_t values[] = {
		0u, 1u, 9u, 999999999u, 1000000000u, 1000000001u,
		1234567890123456789u, UINT64_MAX
	};
	for (size_t i = 0; i < sizeof values / sizeof values[0]; ++i) {
		mu_bignum a;
		uint64_t back = 0u;
		check(mu_bignum_from_u64(&a, values[i]), "from_u64 accepts u64");
		check(mu_bignum_to_u64(&a, &back), "to_u64 accepts u64");
		check(back == values[i], "u64 roundtrip");
	}
}

static void test_add_sub(void) {
	mu_bignum a, b, r;
	mu_bignum_from_u64(&a, 999999999u);
	mu_bignum_from_u64(&b, 1u);
	check(mu_bignum_add(&r, &a, &b), "999999999 + 1 fits");
	check_dec(&r, "1000000000", "carry across one limb");

	mu_bignum_from_u64(&a, UINT64_MAX);
	mu_bignum_from_u64(&b, 1u);
	check(mu_bignum_add(&r, &a, &b), "UINT64_MAX + 1 fits in bignum");
	check_dec(&r, "18446744073709551616", "UINT64_MAX + 1 decimal");

	mu_bignum_from_u64(&a, 1000000000u);
	mu_bignum_from_u64(&b, 1u);
	check(mu_bignum_sub(&r, &a, &b), "1000000000 - 1 fits");
	check_dec(&r, "999999999", "borrow across one limb");

	check(!mu_bignum_sub(&r, &b, &a), "underflow is reported");
	check(mu_bignum_is_zero(&r), "underflow result is zero");
}

static void test_mul_div(void) {
	mu_bignum a, b, r;
	mu_bignum_from_u64(&a, 999999999u);
	mu_bignum_from_u64(&b, 999999999u);
	check(mu_bignum_mul(&r, &a, &b), "999999999^2 fits");
	check_dec(&r, "999999998000000001", "schoolbook multiply");

	mu_bignum_from_u64(&a, 123456789u);
	mu_bignum_from_u64(&b, 987654321u);
	check(mu_bignum_mul(&r, &a, &b), "123456789 * 987654321 fits");
	check_dec(&r, "121932631112635269", "multiply known product");

	mu_bignum_from_u64(&a, 1234567890123456789u);
	check(mu_bignum_div_u32(&a, 10u), "divide by 10");
	check_dec(&a, "123456789012345678", "divide by 10 quotient");

	mu_bignum_from_u64(&a, 1234567890123456789u);
	check(mu_bignum_mod_u32(&a, 10u) == 9u, "mod 10 remainder");

	mu_bignum_from_u64(&a, 1000000000u);
	check(mu_bignum_mul_u32(&r, &a, 3u), "1e9 * 3 fits");
	check_dec(&r, "3000000000", "multiply by u32");
}

static void test_pow(void) {
	mu_bignum a, r;
	mu_bignum_from_u64(&a, 2u);
	check(mu_bignum_pow_u32(&r, &a, 100u), "2^100 fits");
	check_dec(&r, "1267650600228229401496703205376", "2^100");

	mu_bignum_from_u64(&a, 10u);
	check(mu_bignum_pow_u32(&r, &a, 30u), "10^30 fits");
	check_dec(&r, "1000000000000000000000000000000", "10^30");

	mu_bignum_from_u64(&a, 2u);
	check(!mu_bignum_pow_u32(&r, &a, 2000u), "2^2000 overflows capacity");
	check(r.used == MU_BIGNUM_LIMBS, "overflow saturates to a full-width value");
}

static void test_dec(void) {
	static const char* big =
		"1234567890123456789012345678901234567890123456789012345678901234567890";
	mu_bignum a;
	uint64_t v;
	check(mu_bignum_from_dec(&a, big), "parse 70-digit decimal");
	check_dec(&a, big, "70-digit decimal roundtrip");
	check(!mu_bignum_to_u64(&a, &v), "70-digit value does not fit u64");

	check(!mu_bignum_from_dec(&a, "12x"), "parse rejects non-digit");
	check(mu_bignum_is_zero(&a), "failed parse leaves zero");
	check(mu_bignum_from_dec(&a, "  +00042"), "parse accepts space, plus, zeros");
	check_dec(&a, "42", "parse leading zeros");

	char small[4];
	size_t need = mu_bignum_from_dec(&a, "12345") ? mu_bignum_to_dec(&a, small, sizeof small) : 0u;
	check(need == 5u, "to_dec reports required length");
	check(strcmp(small, "123") == 0, "to_dec truncates safely and NUL-terminates");
}

static void test_short(void) {
	check_short(0u, "0", "short zero");
	check_short(999u, "999", "short 999");
	check_short(1000u, "1K", "short 1K");
	check_short(1234u, "1.23K", "short 1.23K");
	check_short(12000u, "12K", "short 12K");
	check_short(123456u, "123K", "short 123K");
	check_short(100000u, "100K", "short keeps integer zeros");
	check_short(1000000u, "1M", "short 1M");
	check_short(1234567u, "1.23M", "short 1.23M");
	check_short(1000000000u, "1B", "short 1B");
	check_short(1000000000000u, "1T", "short 1T");
	check_short(1000000000000000u, "1e15", "short switches to scientific");
	check_short(1234567890123456u, "1.23e15", "short scientific mantissa");
}

static void test_saturate(void) {
	mu_bignum a, one, r;
	mu_bignum_max(&a);
	mu_bignum_from_u64(&one, 1u);
	check(!mu_bignum_add(&r, &a, &one), "max + 1 overflows");
	check(mu_bignum_cmp(&r, &a) == 0, "max + 1 saturates at max");
	check(mu_bignum_mul(&r, &a, &one), "max * 1 fits");
	check(mu_bignum_cmp(&r, &a) == 0, "max * 1 stays max");
	check(!mu_bignum_mul_u32(&r, &a, 2u), "max * 2 overflows");

	char dec[MU_BIGNUM_DEC_CAP];
	size_t n = mu_bignum_to_dec(&a, dec, sizeof dec);
	check(n == MU_BIGNUM_DEC_DIGITS, "max decimal length");
	check(dec[0] == '9' && dec[n - 1u] == '9', "max is all nines");
}

static void test_random_u32(void) {
	uint32_t x = 0x12345678u;
	uint32_t y = 0x9ABCDEF0u;
	for (int i = 0; i < 2000; ++i) {
		x ^= x << 13; x ^= x >> 17; x ^= x << 5;
		y ^= y << 13; y ^= y >> 17; y ^= y << 5;
		uint64_t a64 = (uint64_t)(x >> 1);
		uint64_t b64 = (uint64_t)(y >> 1);
		mu_bignum a, b, r;
		uint64_t got;
		mu_bignum_from_u64(&a, a64);
		mu_bignum_from_u64(&b, b64);
		check(mu_bignum_add(&r, &a, &b), "random add fits");
		check(mu_bignum_to_u64(&r, &got) && got == a64 + b64, "random add matches u64");
		check(mu_bignum_mul(&r, &a, &b), "random mul fits");
		check(mu_bignum_to_u64(&r, &got) && got == a64 * b64, "random mul matches u64");
	}
}

static void test_sanitize(void) {
	mu_bignum a;
	mu_bignum_zero(&a);
	a.used = MU_BIGNUM_LIMBS + 1u;
	mu_bignum_sanitize(&a);
	check(mu_bignum_is_zero(&a), "sanitize rejects used > LIMBS");

	mu_bignum_from_u64(&a, 7u);
	a.limbs[0] = MU_BIGNUM_BASE;
	mu_bignum_sanitize(&a);
	check(mu_bignum_is_zero(&a), "sanitize rejects limb >= BASE");

	mu_bignum_from_u64(&a, 7u);
	a.limbs[1] = 0u;
	a.used = 2u;
	mu_bignum_sanitize(&a);
	check(a.used == 1u && a.limbs[0] == 7u, "sanitize trims zero top limb");
}

int main(void) {
	test_u64_roundtrip();
	test_add_sub();
	test_mul_div();
	test_pow();
	test_dec();
	test_short();
	test_saturate();
	test_random_u32();
	test_sanitize();

	printf("mu_bignum: %d checks, %d failures\n", g_checks, g_fails);
	return g_fails == 0 ? 0 : 1;
}
