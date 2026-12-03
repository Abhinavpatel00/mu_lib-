#pragma once
#ifndef MU_COMPRESS_H
#define MU_COMPRESS_H

/*
 * mu_compress.h -- lossless byte compression (LZ4-style block codec) &
 * Frame-of-Reference (FOR) integer block packing.
 *
 * Problem & insufficiency of existing components:
 *   - mu_fast_codec.h implements StreamVByte (delta u32s only) and mu_save.h
 *     writes uncompressed chunked saves. MU lacked a general-purpose fast byte
 *     block codec and fixed-block bit-packed integer compressor.
 *
 * Memory layout & design:
 *   1. mu_lz_compress / mu_lz_decompress:
 *      - Zero heap allocations; uses a 4096-entry (16 KiB, L1d-resident) hash
 *        table on stack during compression and zero auxiliary table on decode.
 *      - Strictly bounds-checked decoder returns MU_COMPRESS_ERROR (SIZE_MAX)
 *        on truncated, corrupt, or invalid-offset inputs.
 *   2. mu_for_compress_u32 / mu_for_decompress_u32:
 *      - 128-int cache-friendly blocks storing [base min][bit_width][packed],
 *        collapsing constant blocks to 5 bytes and compressing clustered IDs/coords.
 */

#include "mu_common.h"

MU_BEGIN_EXTERN_C

#define MU_COMPRESS_ERROR ((size_t)-1)
#define MU_LZ_HASH_LOG    12u
#define MU_LZ_HASH_SIZE   (1u << MU_LZ_HASH_LOG) /* 4096 entries = 16 KB */
#define MU_LZ_MIN_MATCH   4u
#define MU_LZ_MAX_DIST    65535u
#define MU_FOR_BLOCK_SIZE 128u

MU_FORCE_INLINE uint32_t mu_comp__r32(const uint8_t* p)
{
    uint32_t v;
    MU_MEMCPY(&v, p, 4u);
    return v;
}

MU_FORCE_INLINE void mu_comp__w16(uint8_t* p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

MU_FORCE_INLINE uint16_t mu_comp__r16(const uint8_t* p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

MU_FORCE_INLINE void mu_comp__w32(uint8_t* p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

MU_FORCE_INLINE uint32_t mu_comp__r32le(const uint8_t* p)
{
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

MU_FORCE_INLINE uint32_t mu_comp__lz_hash(uint32_t v)
{
    return (v * UINT32_C(2654435761)) >> (32u - MU_LZ_HASH_LOG);
}

MU_INLINE size_t mu_lz_compress_bound(size_t src_len)
{
    if (src_len > (size_t)UINT32_MAX)
        return 0u;
    size_t extra = src_len / 255u + 32u;
    if (src_len > SIZE_MAX - extra - 4u)
        return 0u;
    return 4u + src_len + extra;
}

MU_INLINE uint8_t* mu_comp__write_ext_len(uint8_t* op, uint8_t* oend, size_t len)
{
    while (len >= 255u)
    {
        if (op >= oend) return NULL;
        *op++ = 255u;
        len -= 255u;
    }
    if (op >= oend) return NULL;
    *op++ = (uint8_t)len;
    return op;
}

MU_INLINE size_t mu_lz_compress(
    const void* src_buf, size_t src_len, void* dst_buf, size_t dst_cap)
{
    if (src_len > (size_t)UINT32_MAX || !dst_buf || dst_cap < 4u)
        return MU_COMPRESS_ERROR;
    if (src_len == 0u)
    {
        mu_comp__w32((uint8_t*)dst_buf, 0u);
        return 4u;
    }
    if (!src_buf)
        return MU_COMPRESS_ERROR;

    const uint8_t* src  = (const uint8_t*)src_buf;
    const uint8_t* iend = src + src_len;
    uint8_t*       dst  = (uint8_t*)dst_buf;
    uint8_t*       op   = dst;
    uint8_t*       oend = dst + dst_cap;

    mu_comp__w32(op, (uint32_t)src_len);
    op += 4u;

    /* Zeroed 16 KB L1-resident hash table stores offset + 1 (0 = empty). */
    uint32_t       ht[MU_LZ_HASH_SIZE];
    MU_MEMSET(ht, 0, sizeof(ht));

    const uint8_t* ip     = src;
    const uint8_t* anchor = src;
    const size_t   mf_lim = (src_len >= 12u) ? (src_len - 12u) : 0u;

    while ((size_t)(ip - src) < mf_lim)
    {
        uint32_t v   = mu_comp__r32(ip);
        uint32_t h   = mu_comp__lz_hash(v);
        uint32_t ref = ht[h];
        ht[h]        = (uint32_t)(ip - src) + 1u;

        if (ref != 0u)
        {
            uint32_t       ref_off = ref - 1u;
            size_t         dist    = (size_t)(ip - src) - (size_t)ref_off;
            const uint8_t* mp      = src + ref_off;
            if (dist > 0u && dist <= MU_LZ_MAX_DIST && mu_comp__r32(mp) == v)
            {
                /* Extend match forward cleanly up to iend - 5 margin for fast tail literals. */
                size_t mlen = 4u;
                while (ip + mlen < iend && mp[mlen] == ip[mlen])
                    ++mlen;

                size_t lit_len = (size_t)(ip - anchor);
                if (op >= oend) return MU_COMPRESS_ERROR;
                uint8_t* tok = op++;
                size_t   ml4 = mlen - MU_LZ_MIN_MATCH;

                *tok = (uint8_t)(((lit_len >= 15u ? 15u : lit_len) << 4) |
                                 (ml4 >= 15u ? 15u : ml4));

                if (lit_len >= 15u)
                {
                    op = mu_comp__write_ext_len(op, oend, lit_len - 15u);
                    if (!op) return MU_COMPRESS_ERROR;
                }
                if ((size_t)(oend - op) < lit_len) return MU_COMPRESS_ERROR;
                if (lit_len > 0u)
                {
                    MU_MEMCPY(op, anchor, lit_len);
                    op += lit_len;
                }

                if ((size_t)(oend - op) < 2u) return MU_COMPRESS_ERROR;
                mu_comp__w16(op, (uint16_t)dist);
                op += 2u;

                if (ml4 >= 15u)
                {
                    op = mu_comp__write_ext_len(op, oend, ml4 - 15u);
                    if (!op) return MU_COMPRESS_ERROR;
                }

                ip += mlen;
                anchor = ip;
                if ((size_t)(ip - src) < mf_lim)
                    ht[mu_comp__lz_hash(mu_comp__r32(ip - 2u))] = (uint32_t)(ip - 2u - src) + 1u;
                continue;
            }
        }
        ++ip;
    }

    /* Emit final trailing literals only if unencoded tail remains. */
    if (anchor < iend)
    {
        size_t last_lit = (size_t)(iend - anchor);
        if (op >= oend) return MU_COMPRESS_ERROR;
        uint8_t* tok = op++;
        *tok = (uint8_t)((last_lit >= 15u ? 15u : last_lit) << 4);
        if (last_lit >= 15u)
        {
            op = mu_comp__write_ext_len(op, oend, last_lit - 15u);
            if (!op) return MU_COMPRESS_ERROR;
        }
        if ((size_t)(oend - op) < last_lit) return MU_COMPRESS_ERROR;
        MU_MEMCPY(op, anchor, last_lit);
        op += last_lit;
    }

    return (size_t)(op - dst);
}

MU_INLINE bool mu_comp__read_ext_len(const uint8_t** ip_p, const uint8_t* iend, size_t* len_p)
{
    const uint8_t* ip = *ip_p;
    for (;;)
    {
        if (ip >= iend) return false;
        uint8_t s = *ip++;
        if (*len_p > SIZE_MAX - (size_t)s) return false;
        *len_p += (size_t)s;
        if (s != 255u) break;
    }
    *ip_p = ip;
    return true;
}

MU_INLINE size_t mu_lz_decompress(
    const void* src_buf, size_t src_len, void* dst_buf, size_t dst_cap)
{
    if (!src_buf || src_len < 4u)
        return MU_COMPRESS_ERROR;

    const uint8_t* src  = (const uint8_t*)src_buf;
    uint32_t       orig = mu_comp__r32le(src);
    if ((size_t)orig > dst_cap)
        return MU_COMPRESS_ERROR;
    if (orig == 0u)
        return (src_len == 4u) ? 0u : MU_COMPRESS_ERROR;
    if (!dst_buf)
        return MU_COMPRESS_ERROR;

    const uint8_t* ip   = src + 4u;
    const uint8_t* iend = src + src_len;
    uint8_t*       dst  = (uint8_t*)dst_buf;
    uint8_t*       op   = dst;
    uint8_t*       oend = dst + orig;

    while (ip < iend)
    {
        uint8_t tok     = *ip++;
        size_t  lit_len = (size_t)(tok >> 4);
        if (lit_len == 15u && !mu_comp__read_ext_len(&ip, iend, &lit_len))
            return MU_COMPRESS_ERROR;

        if (lit_len > (size_t)(iend - ip) || lit_len > (size_t)(oend - op))
            return MU_COMPRESS_ERROR;

        if (lit_len > 0u)
        {
            MU_MEMCPY(op, ip, lit_len);
            ip += lit_len;
            op += lit_len;
        }

        /* Last sequence in a block terminates right after literals (no match). */
        if (ip == iend)
        {
            return (op == oend && (tok & 0x0Fu) == 0u) ? (size_t)orig : MU_COMPRESS_ERROR;
        }

        if ((size_t)(iend - ip) < 2u)
            return MU_COMPRESS_ERROR;
        uint16_t dist = mu_comp__r16(ip);
        ip += 2u;

        if (dist == 0u || (size_t)dist > (size_t)(op - dst))
            return MU_COMPRESS_ERROR;

        size_t match_len = (size_t)(tok & 0x0Fu) + MU_LZ_MIN_MATCH;
        if ((tok & 0x0Fu) == 15u && !mu_comp__read_ext_len(&ip, iend, &match_len))
            return MU_COMPRESS_ERROR;

        if (match_len > (size_t)(oend - op))
            return MU_COMPRESS_ERROR;

        const uint8_t* match = op - dist;
        if (dist >= 8u && (size_t)(oend - op) >= match_len)
        {
            size_t k = 0u;
            for (; k + 8u <= match_len; k += 8u)
                MU_MEMCPY(op + k, match + k, 8u);
            for (; k < match_len; ++k)
                op[k] = match[k];
            op += match_len;
        }
        else
        {
            for (size_t k = 0u; k < match_len; ++k)
                op[k] = match[k];
            op += match_len;
        }
    }

    return (op == oend) ? (size_t)orig : MU_COMPRESS_ERROR;
}

/* ========================================================================= *
 * Frame-of-Reference (FOR) Block Integer Compression (128-element blocks)   *
 * ========================================================================= */

MU_INLINE size_t mu_for_compress_bound_u32(uint32_t count)
{
    uint32_t blocks = (count == 0u) ? 0u : ((count - 1u) / MU_FOR_BLOCK_SIZE + 1u);
    return 4u + (size_t)count * sizeof(uint32_t) + (size_t)blocks * 8u;
}

MU_INLINE uint8_t mu_comp__bit_width_u32(uint32_t x)
{
    if (x == 0u) return 0u;
    uint32_t lz = mu_leading_zeroes_u64((uint64_t)x);
    return (uint8_t)(64u - lz);
}

MU_INLINE size_t mu_for_compress_u32(
    const uint32_t* src, uint32_t count, void* dst_buf, size_t dst_cap)
{
    if (!dst_buf || dst_cap < 4u)
        return MU_COMPRESS_ERROR;
    uint8_t* dst  = (uint8_t*)dst_buf;
    uint8_t* op   = dst;
    uint8_t* oend = dst + dst_cap;
    mu_comp__w32(op, count);
    op += 4u;
    if (count == 0u) return 4u;
    if (!src) return MU_COMPRESS_ERROR;

    uint32_t i = 0u;
    while (i < count)
    {
        uint32_t rem = count - i;
        uint32_t blk = (rem < MU_FOR_BLOCK_SIZE) ? rem : MU_FOR_BLOCK_SIZE;
        uint32_t lo  = src[i];
        uint32_t hi  = src[i];
        for (uint32_t k = 1u; k < blk; ++k)
        {
            uint32_t v = src[i + k];
            if (v < lo) lo = v;
            if (v > hi) hi = v;
        }
        uint8_t bw = mu_comp__bit_width_u32(hi - lo);
        if ((size_t)(oend - op) < 5u) return MU_COMPRESS_ERROR;
        mu_comp__w32(op, lo);
        op[4] = bw;
        op += 5u;

        if (bw > 0u)
        {
            size_t packed_bytes = ((size_t)blk * (size_t)bw + 7u) / 8u;
            if ((size_t)(oend - op) < packed_bytes) return MU_COMPRESS_ERROR;
            MU_MEMSET(op, 0, packed_bytes);

            uint64_t acc  = 0ull;
            uint32_t bits = 0u;
            uint8_t* bp   = op;
            for (uint32_t k = 0u; k < blk; ++k)
            {
                uint64_t d = (uint64_t)(src[i + k] - lo);
                acc |= (d << bits);
                bits += bw;
                while (bits >= 8u)
                {
                    *bp++ = (uint8_t)(acc & 0xFFu);
                    acc >>= 8u;
                    bits -= 8u;
                }
            }
            if (bits > 0u)
                *bp++ = (uint8_t)(acc & 0xFFu);
            op += packed_bytes;
        }
        i += blk;
    }

    return (size_t)(op - dst);
}

MU_INLINE uint32_t mu_for_decompress_u32(
    const void* src_buf, size_t src_len, uint32_t* dst, uint32_t dst_cap)
{
    if (!src_buf || src_len < 4u)
        return UINT32_MAX;
    const uint8_t* src  = (const uint8_t*)src_buf;
    const uint8_t* ip   = src + 4u;
    const uint8_t* iend = src + src_len;
    uint32_t       cnt  = mu_comp__r32le(src);
    if (cnt > dst_cap)
        return UINT32_MAX;
    if (cnt == 0u)
        return (src_len == 4u) ? 0u : UINT32_MAX;
    if (!dst)
        return UINT32_MAX;

    uint32_t i = 0u;
    while (i < cnt)
    {
        if ((size_t)(iend - ip) < 5u) return UINT32_MAX;
        uint32_t base = mu_comp__r32le(ip);
        uint8_t  bw   = ip[4];
        ip += 5u;
        if (bw > 32u) return UINT32_MAX;

        uint32_t rem = cnt - i;
        uint32_t blk = (rem < MU_FOR_BLOCK_SIZE) ? rem : MU_FOR_BLOCK_SIZE;

        if (bw == 0u)
        {
            for (uint32_t k = 0u; k < blk; ++k)
                dst[i + k] = base;
        }
        else
        {
            size_t packed_bytes = ((size_t)blk * (size_t)bw + 7u) / 8u;
            if ((size_t)(iend - ip) < packed_bytes) return UINT32_MAX;

            uint64_t acc  = 0ull;
            uint32_t bits = 0u;
            const uint8_t* bp = ip;
            uint64_t mask = (bw == 32u) ? UINT64_C(0xFFFFFFFF) : ((UINT64_C(1) << bw) - 1ull);
            for (uint32_t k = 0u; k < blk; ++k)
            {
                while (bits < bw)
                {
                    acc |= ((uint64_t)(*bp++)) << bits;
                    bits += 8u;
                }
                dst[i + k] = base + (uint32_t)(acc & mask);
                acc >>= bw;
                bits -= bw;
            }
            ip += packed_bytes;
        }
        i += blk;
    }

    return (ip == iend) ? cnt : UINT32_MAX;
}

MU_END_EXTERN_C

#endif /* MU_COMPRESS_H */
