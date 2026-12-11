#ifndef MU_BIGNUM_H
#define MU_BIGNUM_H

/* mu_bignum.h -- fixed-capacity unsigned big integers for game totals.
 *
 * WHY THIS EXISTS. uint64_t is enough for a score, a coin balance, or a run
 * counter until it is not. A long-lived "total journey score", "birds freed",
 * "gems collected" counter keeps growing across every run, and an incremental
 * or Balatro-shaped game can multiply its way past 2^64 in a single session.
 * Wrapping those numbers is silent corruption; saturating them is a visible,
 * boring failure. This header gives the boring option a name.
 *
 * REPRESENTATION. A number is an array of base-1,000,000,000 limbs, least
 * significant first. Each limb stores nine decimal digits. That makes decimal
 * formatting a limb-by-limb print instead of a repeated divide, and keeps
 * schoolbook multiply products inside uint64_t (1e9 * 1e9 + 1e9 + 1e9 < 2^64).
 * `used` is the number of significant limbs, so zero is used == 0 and no
 * comparison or print path has to scan the whole array.
 *
 * CAPACITY. MU_BIGNUM_LIMBS defaults to 32 limbs = 288 decimal digits. A game
 * that expects to print "naneinf" can override it before including this header:
 *
 *     #define MU_BIGNUM_LIMBS 64u
 *     #include "mu/mu_bignum.h"
 *
 * The capacity is part of the type and therefore part of any struct used as a
 * save record. Pin it in the translation unit that owns that record.
 *
 * SATURATION. Add, multiply, and pow return false on overflow and set the
 * result to MU_BIGNUM_MAX (all limbs = BASE-1, i.e. 999...999). Subtract
 * returns false on underflow and sets the result to zero. The flag is there so
 * a caller can log or show "MAX", but the value remains a valid number that can
 * be formatted and saved. No operation wraps and no operation touches memory
 * outside its operands.
 *
 * WHAT IS HERE: zero/copy/compare, u64 conversion, decimal parse/print, short
 * display ("1.23M", "4.56e20"), add/sub, multiply, multiply/divide by u32,
 * and exponentiation by a u32 exponent.
 *
 * WHAT IS NOT HERE: signed values, big division, floating point, allocation.
 * Those are separate problems; this header is deliberately a value type that
 * can be memcpy'd into a save file. */

#include "mu_macros.h"

#include <stdint.h>
#include <stddef.h>

MU_BEGIN_EXTERN_C

#ifndef MU_BIGNUM_LIMBS
#define MU_BIGNUM_LIMBS 32u
#endif

#define MU_BIGNUM_BASE 1000000000u
#define MU_BIGNUM_BASE_DIGITS 9u
#define MU_BIGNUM_DEC_DIGITS (MU_BIGNUM_LIMBS * MU_BIGNUM_BASE_DIGITS)
#define MU_BIGNUM_DEC_CAP (MU_BIGNUM_DEC_DIGITS + 1u)

typedef struct mu_bignum {
	uint32_t used;                     /* 0 .. MU_BIGNUM_LIMBS, 0 == zero */
	uint32_t limbs[MU_BIGNUM_LIMBS];   /* little-endian base 1e9 */
} mu_bignum;

/* The largest representable value. Saturating operations end here. */
MU_INLINE void mu_bignum_max(mu_bignum* a) {
	a->used = MU_BIGNUM_LIMBS;
	for (uint32_t i = 0; i < MU_BIGNUM_LIMBS; ++i)
		a->limbs[i] = MU_BIGNUM_BASE - 1u;
}

MU_INLINE void mu_bignum_zero(mu_bignum* a) {
	a->used = 0u;
	for (uint32_t i = 0; i < MU_BIGNUM_LIMBS; ++i)
		a->limbs[i] = 0u;
}

/* Repair a value that came from an untrusted byte stream. A valid value has
 * used <= LIMBS, every live limb < BASE, and no zero top limb. Anything else
 * is treated as zero rather than trusted. */
MU_INLINE void mu_bignum_sanitize(mu_bignum* a) {
	if (a->used > MU_BIGNUM_LIMBS) {
		mu_bignum_zero(a);
		return;
	}
	for (uint32_t i = 0; i < a->used; ++i) {
		if (a->limbs[i] >= MU_BIGNUM_BASE) {
			mu_bignum_zero(a);
			return;
		}
	}
	for (uint32_t i = a->used; i < MU_BIGNUM_LIMBS; ++i)
		a->limbs[i] = 0u;
	while (a->used > 0u && a->limbs[a->used - 1u] == 0u)
		--a->used;
}

MU_INLINE void mu_bignum_copy(mu_bignum* dst, const mu_bignum* src) {
	*dst = *src;
}

MU_INLINE bool mu_bignum_is_zero(const mu_bignum* a) {
	return a->used == 0u;
}

MU_INLINE int mu_bignum_cmp(const mu_bignum* a, const mu_bignum* b) {
	if (a->used != b->used)
		return a->used < b->used ? -1 : 1;
	for (uint32_t i = a->used; i > 0u; --i) {
		uint32_t av = a->limbs[i - 1u];
		uint32_t bv = b->limbs[i - 1u];
		if (av != bv)
			return av < bv ? -1 : 1;
	}
	return 0;
}

MU_INLINE bool mu_bignum_from_u64(mu_bignum* a, uint64_t v) {
	mu_bignum_zero(a);
	uint32_t n = 0u;
	while (v != 0u) {
		if (n >= MU_BIGNUM_LIMBS) {
			mu_bignum_max(a);
			return false;
		}
		a->limbs[n++] = (uint32_t)(v % MU_BIGNUM_BASE);
		v /= MU_BIGNUM_BASE;
	}
	a->used = n;
	return true;
}

/* Convert to u64. Returns false if the value does not fit; *out is untouched
 * on failure. */
MU_INLINE bool mu_bignum_to_u64(const mu_bignum* a, uint64_t* out) {
	uint64_t v = 0u;
	for (uint32_t i = a->used; i > 0u; --i) {
		uint32_t limb = a->limbs[i - 1u];
		if (v > (UINT64_MAX - (uint64_t)limb) / (uint64_t)MU_BIGNUM_BASE)
			return false;
		v = v * (uint64_t)MU_BIGNUM_BASE + (uint64_t)limb;
	}
	*out = v;
	return true;
}

/* Internal: replace a with n limbs from src, clearing the tail so a saved
 * struct has no stale limb bytes. */
MU_INLINE void mu__bignum_set_limbs(mu_bignum* a, const uint32_t* src, uint32_t n) {
	for (uint32_t i = 0; i < MU_BIGNUM_LIMBS; ++i)
		a->limbs[i] = i < n ? src[i] : 0u;
	a->used = n;
	while (a->used > 0u && a->limbs[a->used - 1u] == 0u)
		--a->used;
}

/* r = a + b. Saturates and returns false on capacity overflow. Aliasing is
 * allowed (r may be a or b). */
MU_INLINE bool mu_bignum_add(mu_bignum* r, const mu_bignum* a, const mu_bignum* b) {
	uint32_t out[MU_BIGNUM_LIMBS];
	uint32_t n = a->used > b->used ? a->used : b->used;
	uint64_t carry = 0u;
	for (uint32_t i = 0; i < n; ++i) {
		uint64_t av = i < a->used ? (uint64_t)a->limbs[i] : 0u;
		uint64_t bv = i < b->used ? (uint64_t)b->limbs[i] : 0u;
		uint64_t s  = av + bv + carry;
		out[i] = (uint32_t)(s % MU_BIGNUM_BASE);
		carry  = s / MU_BIGNUM_BASE;
	}
	if (carry != 0u) {
		if (n >= MU_BIGNUM_LIMBS) {
			mu_bignum_max(r);
			return false;
		}
		out[n++] = (uint32_t)carry;
	}
	mu__bignum_set_limbs(r, out, n);
	return true;
}

MU_INLINE bool mu_bignum_add_u64(mu_bignum* a, uint64_t v) {
	mu_bignum t;
	if (!mu_bignum_from_u64(&t, v)) {
		mu_bignum_max(a);
		return false;
	}
	return mu_bignum_add(a, a, &t);
}

/* r = a - b. Sets r to zero and returns false when a < b. */
MU_INLINE bool mu_bignum_sub(mu_bignum* r, const mu_bignum* a, const mu_bignum* b) {
	if (mu_bignum_cmp(a, b) < 0) {
		mu_bignum_zero(r);
		return false;
	}
	uint32_t out[MU_BIGNUM_LIMBS];
	uint64_t borrow = 0u;
	for (uint32_t i = 0; i < a->used; ++i) {
		uint64_t av = (uint64_t)a->limbs[i];
		uint64_t bv = i < b->used ? (uint64_t)b->limbs[i] : 0u;
		uint64_t sub = bv + borrow;
		if (av < sub) {
			out[i] = (uint32_t)(av + (uint64_t)MU_BIGNUM_BASE - sub);
			borrow = 1u;
		} else {
			out[i] = (uint32_t)(av - sub);
			borrow = 0u;
		}
	}
	mu__bignum_set_limbs(r, out, a->used);
	return true;
}

MU_INLINE bool mu_bignum_sub_u64(mu_bignum* a, uint64_t v) {
	mu_bignum t;
	if (!mu_bignum_from_u64(&t, v)) {
		mu_bignum_zero(a);
		return false;
	}
	return mu_bignum_sub(a, a, &t);
}

/* r = a * b. Saturates and returns false when the product needs more than
 * MU_BIGNUM_LIMBS limbs. */
MU_INLINE bool mu_bignum_mul(mu_bignum* r, const mu_bignum* a, const mu_bignum* b) {
	if (a->used == 0u || b->used == 0u) {
		mu_bignum_zero(r);
		return true;
	}

	uint32_t out[MU_BIGNUM_LIMBS * 2u];
	for (uint32_t i = 0; i < MU_BIGNUM_LIMBS * 2u; ++i)
		out[i] = 0u;

	for (uint32_t i = 0; i < a->used; ++i) {
		uint64_t carry = 0u;
		for (uint32_t j = 0; j < b->used; ++j) {
			uint64_t cur = (uint64_t)a->limbs[i] * (uint64_t)b->limbs[j]
			             + (uint64_t)out[i + j] + carry;
			out[i + j] = (uint32_t)(cur % MU_BIGNUM_BASE);
			carry = cur / MU_BIGNUM_BASE;
		}
		uint32_t k = i + b->used;
		while (carry != 0u && k < MU_BIGNUM_LIMBS * 2u) {
			uint64_t cur = (uint64_t)out[k] + carry;
			out[k] = (uint32_t)(cur % MU_BIGNUM_BASE);
			carry = cur / MU_BIGNUM_BASE;
			++k;
		}
		if (carry != 0u) {
			mu_bignum_max(r);
			return false;
		}
	}

	for (uint32_t i = MU_BIGNUM_LIMBS; i < MU_BIGNUM_LIMBS * 2u; ++i) {
		if (out[i] != 0u) {
			mu_bignum_max(r);
			return false;
		}
	}

	mu__bignum_set_limbs(r, out, MU_BIGNUM_LIMBS);
	return true;
}

MU_INLINE bool mu_bignum_mul_u32(mu_bignum* r, const mu_bignum* a, uint32_t m) {
	if (a->used == 0u || m == 0u) {
		mu_bignum_zero(r);
		return true;
	}

	uint32_t out[MU_BIGNUM_LIMBS];
	uint64_t carry = 0u;
	for (uint32_t i = 0; i < a->used; ++i) {
		uint64_t cur = (uint64_t)a->limbs[i] * (uint64_t)m + carry;
		out[i] = (uint32_t)(cur % MU_BIGNUM_BASE);
		carry = cur / MU_BIGNUM_BASE;
	}

	uint32_t n = a->used;
	if (carry != 0u) {
		if (n >= MU_BIGNUM_LIMBS) {
			mu_bignum_max(r);
			return false;
		}
		out[n++] = (uint32_t)carry;
	}

	mu__bignum_set_limbs(r, out, n);
	return true;
}

MU_INLINE bool mu_bignum_mul_u64(mu_bignum* r, const mu_bignum* a, uint64_t m) {
	mu_bignum t;
	if (!mu_bignum_from_u64(&t, m)) {
		mu_bignum_max(r);
		return false;
	}
	return mu_bignum_mul(r, a, &t);
}

/* In-place divide by a u32. d == 0 zeroes the value and returns false. */
MU_INLINE bool mu_bignum_div_u32(mu_bignum* a, uint32_t d) {
	if (d == 0u) {
		mu_bignum_zero(a);
		return false;
	}
	uint64_t rem = 0u;
	for (uint32_t i = a->used; i > 0u; --i) {
		uint64_t cur = rem * (uint64_t)MU_BIGNUM_BASE + (uint64_t)a->limbs[i - 1u];
		a->limbs[i - 1u] = (uint32_t)(cur / (uint64_t)d);
		rem = cur % (uint64_t)d;
	}
	while (a->used > 0u && a->limbs[a->used - 1u] == 0u)
		--a->used;
	for (uint32_t i = a->used; i < MU_BIGNUM_LIMBS; ++i)
		a->limbs[i] = 0u;
	return true;
}

MU_INLINE uint32_t mu_bignum_mod_u32(const mu_bignum* a, uint32_t d) {
	if (d == 0u)
		return 0u;
	uint64_t rem = 0u;
	for (uint32_t i = a->used; i > 0u; --i)
		rem = (rem * (uint64_t)MU_BIGNUM_BASE + (uint64_t)a->limbs[i - 1u]) % (uint64_t)d;
	return (uint32_t)rem;
}

/* r = base^exp. Saturates and returns false on overflow. exp == 0 gives 1. */
MU_INLINE bool mu_bignum_pow_u32(mu_bignum* r, const mu_bignum* base, uint32_t exp) {
	mu_bignum result;
	mu_bignum b;
	mu_bignum_from_u64(&result, 1u);
	b = *base;

	while (exp != 0u) {
		if ((exp & 1u) != 0u) {
			if (!mu_bignum_mul(&result, &result, &b)) {
				*r = result;
				return false;
			}
		}
		exp >>= 1u;
		if (exp != 0u) {
			if (!mu_bignum_mul(&b, &b, &b)) {
				mu_bignum_max(r);
				return false;
			}
		}
	}
	*r = result;
	return true;
}

MU_INLINE uint32_t mu__bignum_digits_u32(uint32_t v) {
	uint32_t n = 1u;
	while (v >= 10u) {
		v /= 10u;
		++n;
	}
	return n;
}

MU_INLINE size_t mu_bignum_dec_len(const mu_bignum* a) {
	if (a->used == 0u)
		return 1u;
	return (size_t)(a->used - 1u) * MU_BIGNUM_BASE_DIGITS
	     + (size_t)mu__bignum_digits_u32(a->limbs[a->used - 1u]);
}

/* Full decimal string. Writes at most cap-1 digits plus a NUL and returns the
 * number of characters the value needs (snprintf-style). buf may be NULL when
 * cap is zero. */
MU_INLINE size_t mu_bignum_to_dec(const mu_bignum* a, char* buf, size_t cap) {
	size_t need = mu_bignum_dec_len(a);
	if (buf == NULL || cap == 0u)
		return need;

	size_t pos = 0u;
	if (a->used == 0u) {
		if (pos < cap) buf[pos] = '0';
		++pos;
	} else {
		uint32_t v = a->limbs[a->used - 1u];
		char top[10];
		uint32_t tn = 0u;
		do {
			top[tn++] = (char)('0' + (v % 10u));
			v /= 10u;
		} while (v != 0u);
		for (uint32_t i = tn; i > 0u; --i) {
			if (pos < cap) buf[pos] = top[i - 1u];
			++pos;
		}
		for (uint32_t li = a->used - 1u; li > 0u; --li) {
			uint32_t limb = a->limbs[li - 1u];
			char digits[MU_BIGNUM_BASE_DIGITS];
			for (uint32_t d = MU_BIGNUM_BASE_DIGITS; d > 0u; --d) {
				digits[d - 1u] = (char)('0' + (limb % 10u));
				limb /= 10u;
			}
			for (uint32_t d = 0u; d < MU_BIGNUM_BASE_DIGITS; ++d) {
				if (pos < cap) buf[pos] = digits[d];
				++pos;
			}
		}
	}
	if (cap > 0u)
		buf[pos < cap ? pos : cap - 1u] = '\0';
	return pos;
}

/* Parse a non-negative decimal string. Accepts leading whitespace and an
 * optional '+'. Returns false on any other character or on overflow; the value
 * is left saturated on overflow. */
MU_INLINE bool mu_bignum_from_dec(mu_bignum* a, const char* s) {
	if (s == NULL) {
		mu_bignum_zero(a);
		return false;
	}
	while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r')
		++s;
	if (*s == '+')
		++s;
	if (*s == '\0') {
		mu_bignum_zero(a);
		return false;
	}

	mu_bignum_zero(a);
	bool any = false;
	for (; *s != '\0'; ++s) {
		if (*s < '0' || *s > '9') {
			mu_bignum_zero(a);
			return false;
		}
		any = true;
		uint32_t carry = (uint32_t)(*s - '0');
		for (uint32_t i = 0; i < a->used; ++i) {
			uint64_t cur = (uint64_t)a->limbs[i] * 10u + carry;
			a->limbs[i] = (uint32_t)(cur % MU_BIGNUM_BASE);
			carry = (uint32_t)(cur / MU_BIGNUM_BASE);
		}
		while (carry != 0u) {
			if (a->used >= MU_BIGNUM_LIMBS) {
				mu_bignum_max(a);
				return false;
			}
			a->limbs[a->used++] = carry % MU_BIGNUM_BASE;
			carry /= MU_BIGNUM_BASE;
		}
	}
	if (!any) {
		mu_bignum_zero(a);
		return false;
	}
	for (uint32_t i = a->used; i < MU_BIGNUM_LIMBS; ++i)
		a->limbs[i] = 0u;
	while (a->used > 0u && a->limbs[a->used - 1u] == 0u)
		--a->used;
	return true;
}

/* Compact display: 0..999 verbatim, then 1.23K / 4.56M / 7.89B / 1.23T, and
 * scientific notation (1.23e15) once the value reaches 16 digits. Trailing
 * zeros in the mantissa are removed. Returns the required length. */
MU_INLINE size_t mu_bignum_to_short(const mu_bignum* a, char* buf, size_t cap) {
	char dec[MU_BIGNUM_DEC_CAP];
	size_t n = mu_bignum_to_dec(a, dec, sizeof dec);
	char out[40];
	size_t out_len = 0u;

#define MU__BIGNUM_EMIT(ch) do { if (out_len < sizeof out) out[out_len++] = (char)(ch); } while (0)

	if (n <= 3u) {
		for (size_t i = 0u; i < n; ++i)
			MU__BIGNUM_EMIT(dec[i]);
	} else if (n <= 15u) {
		size_t group = (n - 1u) / 3u;             /* 1..4 */
		size_t int_digits = n - group * 3u;       /* 1..3 */
		bool has_frac = n > int_digits;
		char mant[8];
		size_t mlen = 0u;
		for (size_t i = 0u; i < int_digits; ++i)
			mant[mlen++] = dec[i];
		if (has_frac) {
			mant[mlen++] = '.';
			size_t frac = 3u - int_digits;
			for (size_t i = 0u; i < frac && int_digits + i < n; ++i)
				mant[mlen++] = dec[int_digits + i];
		}
		if (has_frac) {
			while (mlen > 1u && mant[mlen - 1u] == '0')
				--mlen;
			if (mlen > 1u && mant[mlen - 1u] == '.')
				--mlen;
		}
		for (size_t i = 0u; i < mlen; ++i)
			MU__BIGNUM_EMIT(mant[i]);
		const char* suffix = group == 1u ? "K" : (group == 2u ? "M" : (group == 3u ? "B" : "T"));
		for (const char* p = suffix; *p != '\0'; ++p)
			MU__BIGNUM_EMIT(*p);
	} else {
		char mant[8];
		size_t mlen = 0u;
		mant[mlen++] = dec[0];
		if (n > 1u) {
			mant[mlen++] = '.';
			for (size_t i = 1u; i < 3u && i < n; ++i)
				mant[mlen++] = dec[i];
		}
		while (mlen > 1u && mant[mlen - 1u] == '0')
			--mlen;
		if (mlen > 1u && mant[mlen - 1u] == '.')
			--mlen;
		for (size_t i = 0u; i < mlen; ++i)
			MU__BIGNUM_EMIT(mant[i]);
		MU__BIGNUM_EMIT('e');

		uint32_t e = (uint32_t)(n - 1u);
		char ebuf[10];
		uint32_t elen = 0u;
		do {
			ebuf[elen++] = (char)('0' + (e % 10u));
			e /= 10u;
		} while (e != 0u);
		while (elen > 0u)
			MU__BIGNUM_EMIT(ebuf[--elen]);
	}

#undef MU__BIGNUM_EMIT

	if (buf != NULL && cap > 0u) {
		size_t copy = out_len < cap - 1u ? out_len : cap - 1u;
		for (size_t i = 0u; i < copy; ++i)
			buf[i] = out[i];
		buf[copy] = '\0';
	}
	return out_len;
}

MU_END_EXTERN_C

#endif /* MU_BIGNUM_H */
