#pragma once
#ifndef MU_TELEMETRY_H
#define MU_TELEMETRY_H

/*
 * mu_telemetry.h — consent-gated ring-buffered playtest & retention event log.
 *
 * WHY THIS EXISTS: Diagnosing difficulty spikes, rage-quits, and battery/thermal
 * drop-offs requires compact seeded event logs without heap allocations or OS
 * dependencies. This header stores flat 48-byte records in a caller-owned ring
 * buffer, gates writes behind an explicit consent bit, and serializes to a
 * checksummed little-endian binary blob suitable for file export or HTTPS upload.
 */

#include "mu_common.h"
#include <string.h>

MU_BEGIN_EXTERN_C

#define MU_TEL_MAGIC     UINT32_C(0x4C54554D) /* "MUTL" LE */
#define MU_TEL_VERSION   UINT16_C(1)
#define MU_TEL_HDR_BYTES 24u
#define MU_TEL_EV_BYTES  48u

/* Conventional event kinds (games may define custom values >= MU_TEL_USER_BASE). */
enum {
    MU_TEL_SESSION_START = 1u,
    MU_TEL_SESSION_END   = 2u,
    MU_TEL_RUN_START     = 3u,
    MU_TEL_RUN_END       = 4u,
    MU_TEL_QUIT          = 5u,
    MU_TEL_REPORT        = 6u, /* player-triggered "too easy / too hard" report */
    MU_TEL_REWARD        = 7u,
    MU_TEL_DIFF_CHANGE   = 8u,
    MU_TEL_USER_BASE     = 100u
};

/* Coarse OS-agnostic device/battery snapshot flags & enums. */
#define MU_DEV_F_VALID     (1u << 0)
#define MU_DEV_F_CHARGING  (1u << 1)
#define MU_DEV_F_LOW_POWER (1u << 2)

enum {
    MU_BATT_UNKNOWN   = 0u,
    MU_BATT_GOOD      = 1u,
    MU_BATT_OVERHEAT  = 2u,
    MU_BATT_DEAD      = 3u,
    MU_BATT_OVER_VOLT = 4u,
    MU_BATT_COLD      = 5u
};

enum {
    MU_THERM_NONE     = 0u,
    MU_THERM_LIGHT    = 1u,
    MU_THERM_MODERATE = 2u,
    MU_THERM_SEVERE   = 3u,
    MU_THERM_CRITICAL = 4u
};

enum {
    MU_TIER_UNKNOWN = 0u,
    MU_TIER_LOW     = 1u,
    MU_TIER_MID     = 2u,
    MU_TIER_HIGH    = 3u
};

typedef struct mu_device_snap {
    uint8_t  battery_pct;    /* 0..100, or 255 if unknown */
    uint8_t  battery_health; /* MU_BATT_* */
    uint8_t  thermal_state;  /* MU_THERM_* */
    uint8_t  perf_tier;      /* MU_TIER_* */
    uint8_t  flags;          /* MU_DEV_F_* */
    uint8_t  reserved_[3];
    int16_t  temp_deci_c;    /* tenths of degrees C (e.g. 345 => 34.5C) */
    uint16_t ram_mb_div64;   /* coarse total RAM in 64 MiB units */
} mu_device_snap;

MU_STATIC_ASSERT(sizeof(mu_device_snap) == 12, "mu_device_snap expected packed layout");

typedef struct mu_tel_event {
    uint64_t seed;
    uint64_t session_id;
    int64_t  unix_s;
    uint32_t level_index;    /* platform / wave / stage index */
    uint32_t value;          /* score / height / reward amount / report code */
    uint32_t duration_ms;
    uint16_t kind;           /* MU_TEL_* */
    uint16_t cause;          /* game-defined death/quit/report cause */
    int16_t  temp_deci_c;    /* battery temp in tenths of deg C, 0 if unknown */
    uint8_t  difficulty;
    uint8_t  input_mode;
    uint8_t  battery_pct;    /* 0..100 or 255 */
    uint8_t  dev_flags;      /* MU_DEV_F_* */
    uint8_t  battery_health; /* MU_BATT_* */
    uint8_t  thermal_state;  /* MU_THERM_* */
} mu_tel_event;

MU_STATIC_ASSERT(sizeof(mu_tel_event) == 48, "mu_tel_event expected packed layout");

typedef struct mu_tel_header {
    uint32_t magic;
    uint16_t version;
    uint16_t event_size;
    uint32_t game_id;
    uint32_t count;
    uint32_t dropped;
    uint32_t checksum; /* FNV-1a 32 over encoded event payload */
} mu_tel_header;

MU_STATIC_ASSERT(sizeof(mu_tel_header) == 24, "mu_tel_header expected packed layout");

typedef struct mu_tel_log {
    mu_tel_event* buf;
    uint32_t      cap;
    uint32_t      head;    /* oldest element index when count == cap */
    uint32_t      count;
    uint32_t      dropped;
    uint32_t      game_id;
    uint8_t       consented;
    uint8_t       reserved_[3];
} mu_tel_log;

MU_INLINE void mu_tel_init(mu_tel_log* log,
                           mu_tel_event* buf,
                           uint32_t cap,
                           uint32_t game_id,
                           uint8_t consented)
{
    MU_ASSERT(log != NULL);
    MU_ASSERT(cap == 0u || buf != NULL);
    log->buf = buf;
    log->cap = cap;
    log->head = 0u;
    log->count = 0u;
    log->dropped = 0u;
    log->game_id = game_id;
    log->consented = consented ? 1u : 0u;
    log->reserved_[0] = 0u;
    log->reserved_[1] = 0u;
    log->reserved_[2] = 0u;
}

MU_INLINE void mu_tel_clear(mu_tel_log* log)
{
    MU_ASSERT(log != NULL);
    log->head = 0u;
    log->count = 0u;
    log->dropped = 0u;
}

MU_INLINE void mu_tel_set_consent(mu_tel_log* log, uint8_t consented)
{
    MU_ASSERT(log != NULL);
    log->consented = consented ? 1u : 0u;
    if (!log->consented)
        mu_tel_clear(log);
}

MU_INLINE void mu_tel_attach_device(mu_tel_event* ev, const mu_device_snap* dev)
{
    MU_ASSERT(ev != NULL);
    if (!dev || (dev->flags & MU_DEV_F_VALID) == 0u) {
        ev->battery_pct = 255u;
        ev->dev_flags = 0u;
        ev->battery_health = MU_BATT_UNKNOWN;
        ev->thermal_state = MU_THERM_NONE;
        ev->temp_deci_c = 0;
        return;
    }
    ev->battery_pct = dev->battery_pct;
    ev->dev_flags = dev->flags;
    ev->battery_health = dev->battery_health;
    ev->thermal_state = dev->thermal_state;
    ev->temp_deci_c = dev->temp_deci_c;
}

MU_INLINE uint8_t mu_tel_push(mu_tel_log* log, const mu_tel_event* ev)
{
    MU_ASSERT(log != NULL && ev != NULL);
    if (!log->consented || log->cap == 0u || !log->buf)
        return 0u;

    uint32_t slot;
    if (log->count < log->cap) {
        slot = log->head + log->count;
        if (slot >= log->cap) slot -= log->cap;
        log->count += 1u;
    } else {
        slot = log->head;
        log->head += 1u;
        if (log->head >= log->cap) log->head = 0u;
        log->dropped += 1u;
    }
    log->buf[slot] = *ev;
    return 1u;
}

MU_INLINE uint8_t mu_tel_peek(const mu_tel_log* log, uint32_t idx_oldest, mu_tel_event* out)
{
    MU_ASSERT(log != NULL && out != NULL);
    if (idx_oldest >= log->count || log->cap == 0u || !log->buf)
        return 0u;
    uint32_t slot = log->head + idx_oldest;
    if (slot >= log->cap) slot -= log->cap;
    *out = log->buf[slot];
    return 1u;
}

MU_INLINE uint32_t mu_tel_fnv1a32_(const uint8_t* data, size_t len)
{
    uint32_t h = UINT32_C(2166136261);
    for (size_t i = 0u; i < len; ++i) {
        h ^= (uint32_t)data[i];
        h *= UINT32_C(16777619);
    }
    return h;
}

MU_INLINE void mu_tel_put_u16_(uint8_t* p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

MU_INLINE void mu_tel_put_u32_(uint8_t* p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

MU_INLINE void mu_tel_put_u64_(uint8_t* p, uint64_t v)
{
    mu_tel_put_u32_(p, (uint32_t)(v & UINT64_C(0xFFFFFFFF)));
    mu_tel_put_u32_(p + 4, (uint32_t)(v >> 32));
}

MU_INLINE uint16_t mu_tel_get_u16_(const uint8_t* p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

MU_INLINE uint32_t mu_tel_get_u32_(const uint8_t* p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

MU_INLINE uint64_t mu_tel_get_u64_(const uint8_t* p)
{
    return (uint64_t)mu_tel_get_u32_(p) | ((uint64_t)mu_tel_get_u32_(p + 4) << 32);
}

MU_INLINE size_t mu_tel_encoded_size(uint32_t count)
{
    return (size_t)MU_TEL_HDR_BYTES + (size_t)count * (size_t)MU_TEL_EV_BYTES;
}

/* Encodes oldest-first into out_buf. Returns bytes written, or 0 if too small or no consent. */
MU_INLINE size_t mu_tel_encode(const mu_tel_log* log, uint8_t* out_buf, size_t out_cap)
{
    MU_ASSERT(log != NULL);
    if (!log->consented || !out_buf)
        return 0u;
    size_t payload_len = (size_t)log->count * (size_t)MU_TEL_EV_BYTES;
    size_t need = (size_t)MU_TEL_HDR_BYTES + payload_len;
    if (out_cap < need)
        return 0u;

    uint8_t* payload = out_buf + MU_TEL_HDR_BYTES;
    for (uint32_t i = 0u; i < log->count; ++i) {
        mu_tel_event ev;
        mu_tel_peek(log, i, &ev);
        uint8_t* p = payload + (size_t)i * (size_t)MU_TEL_EV_BYTES;
        mu_tel_put_u64_(p + 0,  ev.seed);
        mu_tel_put_u64_(p + 8,  ev.session_id);
        mu_tel_put_u64_(p + 16, (uint64_t)ev.unix_s);
        mu_tel_put_u32_(p + 24, ev.level_index);
        mu_tel_put_u32_(p + 28, ev.value);
        mu_tel_put_u32_(p + 32, ev.duration_ms);
        mu_tel_put_u16_(p + 36, ev.kind);
        mu_tel_put_u16_(p + 38, ev.cause);
        mu_tel_put_u16_(p + 40, (uint16_t)ev.temp_deci_c);
        p[42] = ev.difficulty;
        p[43] = ev.input_mode;
        p[44] = ev.battery_pct;
        p[45] = ev.dev_flags;
        p[46] = ev.battery_health;
        p[47] = ev.thermal_state;
    }

    uint32_t csum = mu_tel_fnv1a32_(payload, payload_len);
    mu_tel_put_u32_(out_buf + 0,  MU_TEL_MAGIC);
    mu_tel_put_u16_(out_buf + 4,  MU_TEL_VERSION);
    mu_tel_put_u16_(out_buf + 6,  (uint16_t)MU_TEL_EV_BYTES);
    mu_tel_put_u32_(out_buf + 8,  log->game_id);
    mu_tel_put_u32_(out_buf + 12, log->count);
    mu_tel_put_u32_(out_buf + 16, log->dropped);
    mu_tel_put_u32_(out_buf + 20, csum);
    return need;
}

/* Validates header magic, version, event size, length, and payload checksum. */
MU_INLINE uint8_t mu_tel_decode_header(const uint8_t* buf, size_t len, mu_tel_header* out_hdr)
{
    if (!buf || !out_hdr || len < MU_TEL_HDR_BYTES)
        return 0u;
    mu_tel_header h;
    h.magic      = mu_tel_get_u32_(buf + 0);
    h.version    = mu_tel_get_u16_(buf + 4);
    h.event_size = mu_tel_get_u16_(buf + 6);
    h.game_id    = mu_tel_get_u32_(buf + 8);
    h.count      = mu_tel_get_u32_(buf + 12);
    h.dropped    = mu_tel_get_u32_(buf + 16);
    h.checksum   = mu_tel_get_u32_(buf + 20);

    if (h.magic != MU_TEL_MAGIC || h.version != MU_TEL_VERSION || h.event_size != MU_TEL_EV_BYTES)
        return 0u;
    size_t rem = len - MU_TEL_HDR_BYTES;
    if ((size_t)h.count > rem / (size_t)MU_TEL_EV_BYTES)
        return 0u;
    size_t payload_len = (size_t)h.count * (size_t)MU_TEL_EV_BYTES;
    if (mu_tel_fnv1a32_(buf + MU_TEL_HDR_BYTES, payload_len) != h.checksum)
        return 0u;
    *out_hdr = h;
    return 1u;
}

MU_INLINE uint8_t mu_tel_decode_event(const uint8_t* buf,
                                      size_t len,
                                      const mu_tel_header* hdr,
                                      uint32_t idx,
                                      mu_tel_event* out_ev)
{
    if (!buf || !hdr || !out_ev || idx >= hdr->count)
        return 0u;
    size_t off = (size_t)MU_TEL_HDR_BYTES + (size_t)idx * (size_t)MU_TEL_EV_BYTES;
    if (off + MU_TEL_EV_BYTES > len)
        return 0u;
    const uint8_t* p = buf + off;
    out_ev->seed           = mu_tel_get_u64_(p + 0);
    out_ev->session_id     = mu_tel_get_u64_(p + 8);
    out_ev->unix_s         = (int64_t)mu_tel_get_u64_(p + 16);
    out_ev->level_index    = mu_tel_get_u32_(p + 24);
    out_ev->value          = mu_tel_get_u32_(p + 28);
    out_ev->duration_ms    = mu_tel_get_u32_(p + 32);
    out_ev->kind           = mu_tel_get_u16_(p + 36);
    out_ev->cause          = mu_tel_get_u16_(p + 38);
    out_ev->temp_deci_c    = (int16_t)mu_tel_get_u16_(p + 40);
    out_ev->difficulty     = p[42];
    out_ev->input_mode     = p[43];
    out_ev->battery_pct    = p[44];
    out_ev->dev_flags      = p[45];
    out_ev->battery_health = p[46];
    out_ev->thermal_state  = p[47];
    return 1u;
}

MU_END_EXTERN_C

#endif /* MU_TELEMETRY_H */
