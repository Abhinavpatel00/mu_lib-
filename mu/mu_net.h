#pragma once
#ifndef MU_NET_H
#define MU_NET_H

/*
 * mu_net.h -- poll-based LAN networking for small games (POSIX sockets:
 * Linux + Android). No threads, no allocation after init, no blocking.
 *
 * DESIGN (data-oriented, AGENTS.md):
 *   - The caller owns the thread. mu_net_poll() is called once per frame
 *     with a monotonic millisecond clock; every socket is non-blocking and
 *     drained with MSG_DONTWAIT loops. A game loop never stalls on I/O.
 *   - Peers and discovered hosts are dense SoA tables (parallel columns,
 *     swap-remove delete, count = existence). No per-peer heap objects,
 *     no pointer chasing: peer_id is a small stable integer, not a handle
 *     to a struct.
 *   - Received packets land in one fixed-capacity power-of-two ring
 *     (mask wrap, no modulo in the hot path); mu_net_pop() consumes them
 *     as whole AoS records -- a packet is always consumed together.
 *   - Zero-is-valid: memset(net,0) is the empty state. Socket fds are
 *     stored fd+1 so 0 means "no socket" (fd 0 is stdin, not empty).
 *
 * CHANNELS:
 *   - UDP  (MU_NET_CH_UDP): unreliable, unordered, for per-tick snapshots.
 *     A full inbox drops the *newest* packet and counts it; stale state
 *     is worthless anyway because the next snapshot supersedes it.
 *   - TCP  (MU_NET_CH_TCP): reliable, ordered per peer, for lobby/control
 *     messages (seed, start, results). Stream framing is a fixed 16-byte
 *     header (magic, version, type, from_id, seq u32 LE, len u16 LE) +
 *     payload; partial reads are reassembled in a fixed per-peer buffer.
 *   - LOCAL(MU_NET_CH_LOCAL): events synthesized by this library
 *     (HOST_FOUND, PEER_JOINED, PEER_LEFT, CONNECT_FAILED) delivered
 *     through the same inbox so the app has exactly one event stream.
 *
 * LOBBY FLOW (host = existence table owner):
 *   host:  mu_net_host_start() -> beacons every MU_NET_BEACON_MS while
 *          mu_net_poll() runs; accepts guests, assigns peer ids 1..7.
 *   guest: mu_net_scan_start() -> mu_net_poll() fills the discovered-host
 *          table; mu_net_join(ip, tcp_port, udp_port) connects.
 *   handshake is automatic: guest sends HELLO{udp_port} on TCP connect,
 *   host replies WELCOME{peer_id, host_udp_port} on TCP. Both packets are
 *   still delivered to the app inbox. Game packets use types >= 128
 *   (MU_NET_PKT_GAME_MIN); types < 128 are library/room vocabulary.
 *
 * Only this header is needed (header-only, like mu_spsc_queue.h). On
 * Android the app still needs the INTERNET permission in its manifest.
 */

#include "mu_common.h"

#if defined(_WIN32)
#error "mu_net.h is POSIX sockets only (Linux/Android)"
#endif

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#if defined(__linux__)
#  ifndef IFF_UP
#    define IFF_UP 0x1
#  endif
#  ifndef IFF_LOOPBACK
#    define IFF_LOOPBACK 0x8
#  endif
#endif

MU_BEGIN_EXTERN_C

#define MU_NET_MAX_PEERS        8u
#define MU_NET_MAX_HOSTS        8u
#define MU_NET_MAX_PAYLOAD      224u
#define MU_NET_WIRE_HDR_BYTES   16u
#define MU_NET_WIRE_MAX_BYTES   (MU_NET_WIRE_HDR_BYTES + MU_NET_MAX_PAYLOAD)
#define MU_NET_STREAM_BUF_BYTES (MU_NET_WIRE_MAX_BYTES * 2u)
#define MU_NET_INBOX_CAP        64u /* power of two */
#define MU_NET_INBOX_MASK       (MU_NET_INBOX_CAP - 1u)

#define MU_NET_DEFAULT_TCP_PORT  47776u
#define MU_NET_DEFAULT_UDP_PORT  47777u
#define MU_NET_DEFAULT_DISC_PORT 47775u

#define MU_NET_BEACON_MS         1000u
#define MU_NET_HOST_EXPIRY_MS    2500u
#define MU_NET_PEER_TIMEOUT_MS   3000u /* UDP-only peers only (see poll) */
#define MU_NET_CONNECT_TIMEOUT_MS 5000u

#define MU_NET_CH_LOCAL 0u
#define MU_NET_CH_TCP   1u
#define MU_NET_CH_UDP   2u

#define MU_NET_PKT_HOST_FOUND     1u /* local: payload ip,tcp,udp,room (LE) */
#define MU_NET_PKT_PEER_JOINED    2u /* local: payload[0] = peer_id */
#define MU_NET_PKT_PEER_LEFT      3u /* local: payload[0] = peer_id */
#define MU_NET_PKT_CONNECT_FAILED 4u /* local: guest TCP connect failed */
#define MU_NET_PKT_HELLO          16u /* tcp: payload[0..1] = sender udp port LE */
#define MU_NET_PKT_WELCOME        17u /* tcp: payload[0]=peer_id, [2..3]=host udp port LE */
#define MU_NET_PKT_BYE            18u /* either channel: peer is leaving */
#define MU_NET_PKT_GAME_MIN       128u

#define MU_NET_ROLE_OFF    0u
#define MU_NET_ROLE_HOST   1u
#define MU_NET_ROLE_SCAN   2u
#define MU_NET_ROLE_GUEST  3u

#define MU_NET_PEER_NONE 0xFFu

/* One packet: consumed whole, hence AoS inside the ring. */
typedef struct mu_net_packet {
    uint8_t  type;
    uint8_t  channel;
    uint8_t  len;   /* valid payload bytes, <= MU_NET_MAX_PAYLOAD */
    uint8_t  peer;  /* stable peer id, MU_NET_PEER_NONE for local discovery */
    uint32_t seq;   /* sender sequence (per peer, per channel) */
    uint8_t  payload[MU_NET_MAX_PAYLOAD];
} mu_net_packet;

typedef struct mu_net_host_info {
    uint32_t ip;        /* host-order IPv4: (a<<24)|(b<<16)|(c<<8)|d */
    uint32_t room_code;
    uint16_t tcp_port;
    uint16_t udp_port;
} mu_net_host_info;

typedef struct mu_net_stats {
    uint32_t packets_in;
    uint32_t packets_out;
    uint32_t packets_dropped;
    uint32_t bytes_in;
    uint32_t bytes_out;
} mu_net_stats;

typedef struct mu_net {
    /* Inbox ring: monotonic head/tail, mask at access (kfifo rule). */
    uint32_t       inbox_head;
    uint32_t       inbox_tail;
    mu_net_packet  inbox[MU_NET_INBOX_CAP];

    /* Peer table (dense SoA; row i exists iff i < peer_count). */
    uint32_t peer_count;
    uint32_t peer_id[MU_NET_MAX_PEERS];
    uint32_t peer_ip[MU_NET_MAX_PEERS]; /* host-order IPv4 */
    uint16_t peer_udp_port[MU_NET_MAX_PEERS];
    int32_t  peer_tcp_fd[MU_NET_MAX_PEERS]; /* fd+1, 0 = UDP-only peer */
    uint32_t peer_seq_tcp[MU_NET_MAX_PEERS];
    uint32_t peer_seq_udp[MU_NET_MAX_PEERS];
    uint64_t peer_last_seen_ms[MU_NET_MAX_PEERS];
    uint8_t  peer_udp_seen[MU_NET_MAX_PEERS];
    uint16_t peer_rx_have[MU_NET_MAX_PEERS];
    uint16_t peer_tx_len[MU_NET_MAX_PEERS];
    uint16_t peer_tx_off[MU_NET_MAX_PEERS];
    uint8_t  peer_rx_buf[MU_NET_MAX_PEERS][MU_NET_STREAM_BUF_BYTES];
    uint8_t  peer_tx_buf[MU_NET_MAX_PEERS][MU_NET_STREAM_BUF_BYTES];

    /* Discovered-host table (dense SoA, scan role). */
    uint32_t host_count;
    uint32_t host_ip[MU_NET_MAX_HOSTS];
    uint32_t host_room_code[MU_NET_MAX_HOSTS];
    uint16_t host_tcp_port[MU_NET_MAX_HOSTS];
    uint16_t host_udp_port[MU_NET_MAX_HOSTS];
    uint64_t host_last_seen_ms[MU_NET_MAX_HOSTS];

    /* Sockets (fd+1) and session scalars. */
    int32_t  disc_fd;
    int32_t  listen_fd;
    int32_t  udp_fd;
    uint8_t  role;
    uint8_t  connecting;
    uint8_t  local_id;
    uint8_t  next_peer_id;
    uint16_t disc_port;
    uint16_t tcp_port;
    uint16_t udp_port; /* our bound UDP port (actual, after ephemeral bind) */
    uint32_t room_code;
    uint32_t remote_ip; /* guest: host ip, host-order */
    uint64_t next_beacon_ms;
    uint64_t connect_start_ms;

    mu_net_stats stats;
} mu_net;

MU_STATIC_ASSERT((MU_NET_INBOX_CAP & (MU_NET_INBOX_CAP - 1u)) == 0u, "inbox cap must be pow2");
MU_STATIC_ASSERT(sizeof(mu_net_packet) == 8u + MU_NET_MAX_PAYLOAD, "packet layout changed");

/* ------------------------------------------------------------------ */
/* small helpers                                                       */
/* ------------------------------------------------------------------ */

MU_INLINE uint64_t mu_net_now_ms(void)
{
#if defined(CLOCK_MONOTONIC)
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return 0u;
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
#else
    clock_t c = clock();
    if (c == (clock_t)-1)
        return 0u;
    return (uint64_t)(((double)c * 1000.0) / (double)CLOCKS_PER_SEC);
#endif
}

MU_INLINE void mu_net__put_u16_le(uint8_t * MU_RESTRICT p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

MU_INLINE void mu_net__put_u32_le(uint8_t * MU_RESTRICT p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

MU_INLINE uint16_t mu_net__get_u16_le(const uint8_t * MU_RESTRICT p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

MU_INLINE uint32_t mu_net__get_u32_le(const uint8_t * MU_RESTRICT p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* "1.2.3.4" -> host-order packed ip. Returns false on malformed input. */
MU_INLINE bool mu_net_parse_ipv4(const char *s, uint32_t *out_ip_host_order)
{
    uint32_t ip = 0;
    uint32_t part = 0;
    int parts = 0;
    const char *p = s;
    if (!s || !out_ip_host_order)
        return false;
    for (;;) {
        char c = *p;
        if (c >= '0' && c <= '9') {
            part = part * 10u + (uint32_t)(c - '0');
            if (part > 255u)
                return false;
        } else if (c == '.' || c == '\0') {
            ip = (ip << 8) | part;
            part = 0;
            ++parts;
            if (c == '\0')
                break;
        } else {
            return false;
        }
        ++p;
    }
    if (parts != 4)
        return false;
    *out_ip_host_order = ip;
    return true;
}

MU_INLINE void mu_net_format_ipv4(uint32_t ip_host_order, char *buf, uint32_t buf_cap)
{
    if (!buf || buf_cap < 16u)
        return;
    snprintf(buf, buf_cap, "%u.%u.%u.%u",
             (unsigned)((ip_host_order >> 24) & 0xFFu), (unsigned)((ip_host_order >> 16) & 0xFFu),
             (unsigned)((ip_host_order >> 8) & 0xFFu), (unsigned)(ip_host_order & 0xFFu));
}

/* Best non-loopback IPv4 (prefers wlan/en/eth), for showing "join my IP". */
MU_INLINE bool mu_net_local_ipv4(uint32_t *out_ip_host_order)
{
    struct ifaddrs *list = NULL;
    struct ifaddrs *cur;
    uint32_t best_ip = 0;
    int best_score = -1;
    if (!out_ip_host_order)
        return false;
    if (getifaddrs(&list) != 0)
        return false;
    for (cur = list; cur; cur = cur->ifa_next) {
        uint32_t ip;
        int score;
        if (!cur->ifa_addr || cur->ifa_addr->sa_family != AF_INET)
            continue;
        ip = ntohl(((struct sockaddr_in *)cur->ifa_addr)->sin_addr.s_addr);
        if (((ip >> 24) & 0xFFu) == 127u)
            continue; /* loopback */
        score = 1;
        if (cur->ifa_name && (strncmp(cur->ifa_name, "wlan", 4) == 0 ||
                              strncmp(cur->ifa_name, "en", 2) == 0 ||
                              strncmp(cur->ifa_name, "eth", 3) == 0))
            score = 2;
        if (score > best_score) {
            best_score = score;
            best_ip = ip;
        }
    }
    freeifaddrs(list);
    if (best_score < 0)
        return false;
    *out_ip_host_order = best_ip;
    return true;
}

/* ------------------------------------------------------------------ */
/* socket plumbing (cold setup path; invariants checked here)          */
/* ------------------------------------------------------------------ */

MU_INLINE bool mu_net__set_nonblock(int fd)
{
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0)
        return false;
    return fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

MU_INLINE bool mu_net__fill_addr(struct sockaddr_in *addr, uint32_t ip_host_order, uint16_t port)
{
    memset(addr, 0, sizeof(*addr));
    addr->sin_family = AF_INET;
    addr->sin_port = htons(port);
    addr->sin_addr.s_addr = htonl(ip_host_order);
    return true;
}

/*
 * Send `buf` to the directed broadcast address of every UP, non-loopback IPv4
 * interface (ip | ~netmask), then once to limited broadcast (255.255.255.255)
 * as a fallback. A single limited-broadcast send follows the *default route*:
 * that is fine on a Wi-Fi client (default route is the router) but on a phone
 * in hotspot/AP mode the default route is cellular, so the beacon never
 * reaches the tethered guests. Directed broadcasts follow each connected
 * route instead and are delivered on the AP subnet.
 * Returns the number of successful sends. Called once per second (beacon).
 */
MU_INLINE uint32_t mu_net__send_bcast_all(int fd, const void *buf, size_t len, uint16_t port)
{
    struct ifaddrs *list = NULL;
    struct ifaddrs *cur;
    uint32_t sent = 0;
    if (getifaddrs(&list) != 0)
        return 0;
    for (cur = list; cur; cur = cur->ifa_next) {
        uint32_t ip, mask, bcast;
        struct sockaddr_in addr;
        if (!cur->ifa_addr || cur->ifa_addr->sa_family != AF_INET)
            continue;
        if (!cur->ifa_netmask || !(cur->ifa_flags & IFF_UP) ||
            (cur->ifa_flags & IFF_LOOPBACK))
            continue;
        ip = ntohl(((struct sockaddr_in *)cur->ifa_addr)->sin_addr.s_addr);
        mask = ntohl(((struct sockaddr_in *)cur->ifa_netmask)->sin_addr.s_addr);
        if (((ip >> 24) & 0xFFu) == 127u || mask == 0xFFFFFFFFu)
            continue; /* loopback or /32: no broadcast address */
        bcast = ip | ~mask;
        if (bcast == ip)
            continue;
        mu_net__fill_addr(&addr, bcast, port);
        if (sendto(fd, buf, len, 0, (struct sockaddr *)&addr, sizeof(addr)) >= 0)
            sent++;
    }
    freeifaddrs(list);
    {
        struct sockaddr_in addr;
        mu_net__fill_addr(&addr, 0xFFFFFFFFu, port);
        if (sendto(fd, buf, len, 0, (struct sockaddr *)&addr, sizeof(addr)) >= 0)
            sent++;
    }
    return sent;
}

/* Returns fd+1, or 0 on failure. port 0 leaves it ephemeral (no bind). */
MU_INLINE int32_t mu_net__udp_socket(uint16_t port, bool broadcast)
{
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    int on = 1;
    struct sockaddr_in addr;
    if (fd < 0)
        return 0;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
    if (broadcast)
        setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &on, sizeof(on));
    if (port != 0) {
        mu_net__fill_addr(&addr, 0u, port);
        if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
            close(fd);
            return 0;
        }
    }
    if (!mu_net__set_nonblock(fd)) {
        close(fd);
        return 0;
    }
    return fd + 1;
}

MU_INLINE int32_t mu_net__tcp_listener(uint16_t port)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    int on = 1;
    struct sockaddr_in addr;
    if (fd < 0)
        return 0;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
    mu_net__fill_addr(&addr, 0u, port);
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0 ||
        listen(fd, MU_NET_MAX_PEERS) != 0 || !mu_net__set_nonblock(fd)) {
        close(fd);
        return 0;
    }
    return fd + 1;
}

MU_INLINE uint16_t mu_net__bound_udp_port(int32_t udp_fd_plus1)
{
    struct sockaddr_in addr;
    socklen_t len = sizeof(addr);
    if (udp_fd_plus1 <= 0)
        return 0;
    memset(&addr, 0, sizeof(addr));
    if (getsockname((int)(udp_fd_plus1 - 1), (struct sockaddr *)&addr, &len) != 0)
        return 0;
    return ntohs(addr.sin_port);
}

/* ------------------------------------------------------------------ */
/* inbox ring + peer/host tables                                       */
/* ------------------------------------------------------------------ */

MU_INLINE bool mu_net__push_inbox(mu_net * MU_RESTRICT net, uint8_t type, uint8_t channel,
                                  uint8_t peer, uint32_t seq, const uint8_t *payload, uint32_t len)
{
    uint32_t head = net->inbox_head;
    mu_net_packet *slot;
    if (head - net->inbox_tail >= MU_NET_INBOX_CAP) {
        net->stats.packets_dropped++;
        return false;
    }
    slot = &net->inbox[head & MU_NET_INBOX_MASK];
    slot->type = type;
    slot->channel = channel;
    slot->len = (uint8_t)len;
    slot->peer = peer;
    slot->seq = seq;
    if (len) {
        memcpy(slot->payload, payload, len);
        if (len < MU_NET_MAX_PAYLOAD)
            memset(slot->payload + len, 0, MU_NET_MAX_PAYLOAD - len);
    }
    net->inbox_head = head + 1u;
    net->stats.packets_in++;
    return true;
}

MU_INLINE bool mu_net__push_local(mu_net * MU_RESTRICT net, uint8_t type, uint8_t peer,
                                  const uint8_t *payload, uint32_t len)
{
    return mu_net__push_inbox(net, type, MU_NET_CH_LOCAL, peer, 0u, payload, len);
}

MU_INLINE int32_t mu_net__peer_index(const mu_net *net, uint32_t peer_id)
{
    uint32_t i;
    for (i = 0; i < net->peer_count; ++i) {
        if (net->peer_id[i] == peer_id)
            return (int32_t)i;
    }
    return -1;
}

/* Append a peer row; caller validated capacity. Returns dense index. */
MU_INLINE int32_t mu_net__peer_add(mu_net * MU_RESTRICT net, uint32_t ip, uint16_t udp_port,
                                   int32_t tcp_fd_plus1, uint64_t now_ms)
{
    uint32_t i = net->peer_count++;
    net->peer_id[i] = (net->role == MU_NET_ROLE_HOST) ? net->next_peer_id++ : 0u;
    if (net->role == MU_NET_ROLE_HOST && net->next_peer_id == 0u)
        net->next_peer_id = 1u;
    net->peer_ip[i] = ip;
    net->peer_udp_port[i] = udp_port;
    net->peer_tcp_fd[i] = tcp_fd_plus1;
    net->peer_seq_tcp[i] = 0;
    net->peer_seq_udp[i] = 0;
    net->peer_last_seen_ms[i] = now_ms;
    net->peer_udp_seen[i] = 0;
    net->peer_rx_have[i] = 0;
    net->peer_tx_len[i] = 0;
    net->peer_tx_off[i] = 0;
    return (int32_t)i;
}

/* Swap-remove dense row idx; the last row's columns overwrite it. */
MU_INLINE void mu_net__peer_remove(mu_net * MU_RESTRICT net, uint32_t idx, bool emit_left)
{
    uint32_t last = net->peer_count - 1u;
    uint8_t left_id = (uint8_t)net->peer_id[idx];
    uint8_t payload[1];
    if (net->peer_tcp_fd[idx] > 0)
        close((int)(net->peer_tcp_fd[idx] - 1));
    if (idx != last) {
        net->peer_id[idx] = net->peer_id[last];
        net->peer_ip[idx] = net->peer_ip[last];
        net->peer_udp_port[idx] = net->peer_udp_port[last];
        net->peer_tcp_fd[idx] = net->peer_tcp_fd[last];
        net->peer_seq_tcp[idx] = net->peer_seq_tcp[last];
        net->peer_seq_udp[idx] = net->peer_seq_udp[last];
        net->peer_last_seen_ms[idx] = net->peer_last_seen_ms[last];
        net->peer_udp_seen[idx] = net->peer_udp_seen[last];
        net->peer_rx_have[idx] = net->peer_rx_have[last];
        net->peer_tx_len[idx] = net->peer_tx_len[last];
        net->peer_tx_off[idx] = net->peer_tx_off[last];
        memcpy(net->peer_rx_buf[idx], net->peer_rx_buf[last], MU_NET_STREAM_BUF_BYTES);
        memcpy(net->peer_tx_buf[idx], net->peer_tx_buf[last], MU_NET_STREAM_BUF_BYTES);
    }
    net->peer_count = last;
    net->peer_tcp_fd[last] = 0;
    net->peer_rx_have[last] = 0;
    net->peer_tx_len[last] = 0;
    net->peer_tx_off[last] = 0;
    if (emit_left) {
        payload[0] = left_id;
        mu_net__push_local(net, MU_NET_PKT_PEER_LEFT, left_id, payload, 1u);
    }
}

MU_INLINE void mu_net__host_remove(mu_net * MU_RESTRICT net, uint32_t idx)
{
    uint32_t last = net->host_count - 1u;
    if (idx != last) {
        net->host_ip[idx] = net->host_ip[last];
        net->host_room_code[idx] = net->host_room_code[last];
        net->host_tcp_port[idx] = net->host_tcp_port[last];
        net->host_udp_port[idx] = net->host_udp_port[last];
        net->host_last_seen_ms[idx] = net->host_last_seen_ms[last];
    }
    net->host_count = last;
}

/* ------------------------------------------------------------------ */
/* lifecycle + roles                                                   */
/* ------------------------------------------------------------------ */

MU_INLINE void mu_net_init(mu_net *net)
{
    memset(net, 0, sizeof(*net));
    net->local_id = MU_NET_PEER_NONE;
}

MU_INLINE void mu_net_close(mu_net *net)
{
    uint32_t i;
    for (i = 0; i < net->peer_count; ++i) {
        if (net->peer_tcp_fd[i] > 0)
            close((int)(net->peer_tcp_fd[i] - 1));
    }
    if (net->disc_fd > 0)
        close((int)(net->disc_fd - 1));
    if (net->listen_fd > 0)
        close((int)(net->listen_fd - 1));
    if (net->udp_fd > 0)
        close((int)(net->udp_fd - 1));
    memset(net, 0, sizeof(*net));
    net->local_id = MU_NET_PEER_NONE;
}

MU_INLINE bool mu_net_host_start(mu_net * MU_RESTRICT net, uint32_t room_code,
                                 uint16_t tcp_port, uint16_t udp_port, uint16_t disc_port)
{
    if (net->role != MU_NET_ROLE_OFF)
        mu_net_close(net);
    net->room_code = room_code;
    net->tcp_port = tcp_port;
    net->udp_port = udp_port;
    net->disc_port = disc_port;
    net->local_id = 0;
    net->next_peer_id = 1;
    net->disc_fd = mu_net__udp_socket(disc_port, true);
    net->udp_fd = mu_net__udp_socket(udp_port, false);
    net->listen_fd = mu_net__tcp_listener(tcp_port);
    if (!net->disc_fd || !net->udp_fd || !net->listen_fd) {
        mu_net_close(net);
        return false;
    }
    net->role = MU_NET_ROLE_HOST;
    net->next_beacon_ms = mu_net_now_ms(); /* first poll beacons immediately */
    return true;
}

MU_INLINE bool mu_net_scan_start(mu_net * MU_RESTRICT net, uint16_t disc_port)
{
    if (net->role != MU_NET_ROLE_OFF)
        mu_net_close(net);
    net->disc_port = disc_port;
    net->disc_fd = mu_net__udp_socket(disc_port, true);
    if (!net->disc_fd) {
        mu_net_close(net);
        return false;
    }
    net->role = MU_NET_ROLE_SCAN;
    return true;
}

MU_INLINE bool mu_net_join(mu_net * MU_RESTRICT net, uint32_t ip_host_order,
                           uint16_t tcp_port, uint16_t udp_port)
{
    int fd;
    int rc;
    struct sockaddr_in addr;
    uint32_t idx;
    if (net->role != MU_NET_ROLE_OFF)
        mu_net_close(net);
    if (net->peer_count >= MU_NET_MAX_PEERS)
        return false;
    net->role = MU_NET_ROLE_GUEST;
    net->remote_ip = ip_host_order;
    net->tcp_port = tcp_port;
    net->udp_fd = mu_net__udp_socket(udp_port, false);
    if (!net->udp_fd) {
        mu_net_close(net);
        return false;
    }
    net->udp_port = mu_net__bound_udp_port(net->udp_fd);
    fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0 || !mu_net__set_nonblock(fd)) {
        if (fd >= 0)
            close(fd);
        mu_net_close(net);
        return false;
    }
    idx = (uint32_t)mu_net__peer_add(net, ip_host_order, 0u, fd + 1, mu_net_now_ms());
    mu_net__fill_addr(&addr, ip_host_order, tcp_port);
    rc = connect(fd, (struct sockaddr *)&addr, sizeof(addr));
    if (rc == 0) {
        uint8_t hello[2];
        mu_net__put_u16_le(hello, net->udp_port);
        /* queue HELLO directly on peer 0 (defined below via tx buffer) */
        net->peer_tx_len[idx] = 0;
        net->peer_tx_off[idx] = 0;
        /* fall through: HELLO is queued at the end of join */
        net->connecting = 0;
        {
            uint8_t *tx = net->peer_tx_buf[idx];
            uint32_t seq = ++net->peer_seq_tcp[idx];
            tx[0] = 'N'; tx[1] = 'E'; tx[2] = 'T'; tx[3] = '1';
            tx[4] = 1; tx[5] = MU_NET_PKT_HELLO; tx[6] = 0; tx[7] = 0;
            mu_net__put_u32_le(tx + 8, seq);
            mu_net__put_u16_le(tx + 12, 2u);
            tx[14] = 0; tx[15] = 0;
            memcpy(tx + MU_NET_WIRE_HDR_BYTES, hello, 2u);
            net->peer_tx_len[idx] = (uint16_t)(MU_NET_WIRE_HDR_BYTES + 2u);
            net->stats.packets_out++;
        }
    } else if (errno == EINPROGRESS) {
        net->connecting = 1;
        net->connect_start_ms = mu_net_now_ms();
    } else {
        mu_net_close(net);
        return false;
    }
    return true;
}

/* ------------------------------------------------------------------ */
/* sending                                                             */
/* ------------------------------------------------------------------ */

MU_INLINE void mu_net__build_hdr(uint8_t * MU_RESTRICT p, uint8_t type, uint8_t from_id,
                                 uint32_t seq, uint16_t len)
{
    p[0] = 'N'; p[1] = 'E'; p[2] = 'T'; p[3] = '1';
    p[4] = 1; /* protocol version */
    p[5] = type;
    p[6] = from_id;
    p[7] = 0;
    mu_net__put_u32_le(p + 8, seq);
    mu_net__put_u16_le(p + 12, len);
    p[14] = 0;
    p[15] = 0;
}

MU_INLINE bool mu_net_send_tcp(mu_net * MU_RESTRICT net, uint32_t peer_id, uint8_t type,
                               const uint8_t *payload, uint32_t len)
{
    int32_t idx = mu_net__peer_index(net, peer_id);
    uint32_t total;
    uint8_t *tx;
    uint32_t seq;
    if (idx < 0 || len > MU_NET_MAX_PAYLOAD || (len && !payload))
        return false;
    total = MU_NET_WIRE_HDR_BYTES + len;
    tx = net->peer_tx_buf[idx];
    if (net->peer_tx_off[idx] == net->peer_tx_len[idx]) {
        net->peer_tx_len[idx] = 0;
        net->peer_tx_off[idx] = 0;
    } else if (net->peer_tx_off[idx] > 0 &&
               (uint32_t)net->peer_tx_len[idx] + total > MU_NET_STREAM_BUF_BYTES) {
        uint32_t remain = (uint32_t)net->peer_tx_len[idx] - net->peer_tx_off[idx];
        memmove(tx, tx + net->peer_tx_off[idx], remain);
        net->peer_tx_len[idx] = (uint16_t)remain;
        net->peer_tx_off[idx] = 0;
    }
    if ((uint32_t)net->peer_tx_len[idx] + total > MU_NET_STREAM_BUF_BYTES) {
        net->stats.packets_dropped++;
        return false;
    }
    seq = ++net->peer_seq_tcp[idx];
    mu_net__build_hdr(tx + net->peer_tx_len[idx], type, net->local_id, seq, (uint16_t)len);
    if (len)
        memcpy(tx + net->peer_tx_len[idx] + MU_NET_WIRE_HDR_BYTES, payload, len);
    net->peer_tx_len[idx] = (uint16_t)(net->peer_tx_len[idx] + total);
    net->stats.packets_out++;
    return true;
}

MU_INLINE uint32_t mu_net_send_tcp_all(mu_net * MU_RESTRICT net, uint8_t type,
                                       const uint8_t *payload, uint32_t len)
{
    uint32_t i, sent = 0;
    for (i = 0; i < net->peer_count; ++i)
        sent += mu_net_send_tcp(net, net->peer_id[i], type, payload, len) ? 1u : 0u;
    return sent;
}

MU_INLINE bool mu_net_send_udp(mu_net * MU_RESTRICT net, uint32_t peer_id, uint8_t type,
                               const uint8_t *payload, uint32_t len)
{
    int32_t idx = mu_net__peer_index(net, peer_id);
    uint8_t buf[MU_NET_WIRE_MAX_BYTES];
    uint32_t seq;
    struct sockaddr_in addr;
    ssize_t n;
    if (idx < 0 || len > MU_NET_MAX_PAYLOAD || (len && !payload) ||
        net->udp_fd <= 0 || net->peer_udp_port[idx] == 0)
        return false;
    seq = ++net->peer_seq_udp[idx];
    mu_net__build_hdr(buf, type, net->local_id, seq, (uint16_t)len);
    if (len)
        memcpy(buf + MU_NET_WIRE_HDR_BYTES, payload, len);
    mu_net__fill_addr(&addr, net->peer_ip[idx], net->peer_udp_port[idx]);
    n = sendto((int)(net->udp_fd - 1), buf, MU_NET_WIRE_HDR_BYTES + len, 0,
               (struct sockaddr *)&addr, sizeof(addr));
    if (n != (ssize_t)(MU_NET_WIRE_HDR_BYTES + len)) {
        net->stats.packets_dropped++;
        return false;
    }
    net->stats.packets_out++;
    net->stats.bytes_out += (uint32_t)n;
    return true;
}

MU_INLINE uint32_t mu_net_send_udp_all(mu_net * MU_RESTRICT net, uint8_t type,
                                       const uint8_t *payload, uint32_t len)
{
    uint32_t i, sent = 0;
    for (i = 0; i < net->peer_count; ++i)
        sent += mu_net_send_udp(net, net->peer_id[i], type, payload, len) ? 1u : 0u;
    return sent;
}

/* ------------------------------------------------------------------ */
/* polling: the one per-frame transform over socket + table state      */
/* ------------------------------------------------------------------ */

MU_INLINE uint32_t mu_net_poll(mu_net * MU_RESTRICT net, uint64_t now_ms)
{
    uint32_t queued_at_start = net->inbox_head;
    uint32_t i;

    /* Host beacon (once per second while hosting). */
    if (net->role == MU_NET_ROLE_HOST && net->disc_fd > 0 &&
        now_ms >= net->next_beacon_ms) {
        uint8_t beacon[12];
        beacon[0] = 'M'; beacon[1] = 'U'; beacon[2] = 'H'; beacon[3] = 'B';
        mu_net__put_u32_le(beacon + 4, net->room_code);
        mu_net__put_u16_le(beacon + 8, net->tcp_port);
        mu_net__put_u16_le(beacon + 10, net->udp_port);
        (void)mu_net__send_bcast_all((int)(net->disc_fd - 1), beacon, sizeof(beacon),
                                    net->disc_port);
        net->next_beacon_ms = now_ms + MU_NET_BEACON_MS;
    }

    /* Discovery beacons -> dense host table (upsert by ip+room). */
    if (net->disc_fd > 0) {
        uint32_t iter;
        for (iter = 0; iter < 16u; ++iter) {
            uint8_t buf[12];
            struct sockaddr_in from;
            socklen_t from_len = sizeof(from);
            ssize_t n = recvfrom((int)(net->disc_fd - 1), buf, sizeof(buf), 0,
                                 (struct sockaddr *)&from, &from_len);
            uint32_t ip, room;
            uint16_t tcp_port, udp_port;
            int32_t found = -1;
            if (n < 0)
                break; /* EAGAIN: drained */
            if (n < (ssize_t)sizeof(buf) || buf[0] != 'M' || buf[1] != 'U' ||
                buf[2] != 'H' || buf[3] != 'B')
                continue;
            ip = ntohl(from.sin_addr.s_addr);
            room = mu_net__get_u32_le(buf + 4);
            tcp_port = mu_net__get_u16_le(buf + 8);
            udp_port = mu_net__get_u16_le(buf + 10);
            for (i = 0; i < net->host_count; ++i) {
                if (net->host_ip[i] == ip && net->host_room_code[i] == room) {
                    found = (int32_t)i;
                    break;
                }
            }
            if (found >= 0) {
                net->host_tcp_port[found] = tcp_port;
                net->host_udp_port[found] = udp_port;
                net->host_last_seen_ms[found] = now_ms;
            } else if (net->host_count < MU_NET_MAX_HOSTS) {
                uint8_t ev[12];
                uint32_t h = net->host_count++;
                net->host_ip[h] = ip;
                net->host_room_code[h] = room;
                net->host_tcp_port[h] = tcp_port;
                net->host_udp_port[h] = udp_port;
                net->host_last_seen_ms[h] = now_ms;
                mu_net__put_u32_le(ev, ip);
                mu_net__put_u16_le(ev + 4, tcp_port);
                mu_net__put_u16_le(ev + 6, udp_port);
                mu_net__put_u32_le(ev + 8, room);
                mu_net__push_local(net, MU_NET_PKT_HOST_FOUND, MU_NET_PEER_NONE, ev, 12u);
            }
        }
    }

    /* Guest connect completion. */
    if (net->connecting && net->peer_count > 0 && net->peer_tcp_fd[0] > 0) {
        struct pollfd pfd;
        int fd = (int)(net->peer_tcp_fd[0] - 1);
        int err = 0;
        socklen_t err_len = sizeof(err);
        pfd.fd = fd;
        pfd.events = POLLOUT;
        pfd.revents = 0;
        if (poll(&pfd, 1, 0) > 0 && (pfd.revents & POLLOUT)) {
            if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &err_len) == 0 && err == 0) {
                uint8_t hello[2];
                net->connecting = 0;
                net->peer_last_seen_ms[0] = now_ms;
                mu_net__put_u16_le(hello, net->udp_port);
                mu_net_send_tcp(net, 0u, MU_NET_PKT_HELLO, hello, 2u);
            } else {
                net->connecting = 0;
                mu_net__peer_remove(net, 0u, false);
                mu_net__push_local(net, MU_NET_PKT_CONNECT_FAILED, MU_NET_PEER_NONE, NULL, 0u);
            }
        } else if (now_ms - net->connect_start_ms > MU_NET_CONNECT_TIMEOUT_MS) {
            net->connecting = 0;
            mu_net__peer_remove(net, 0u, false);
            mu_net__push_local(net, MU_NET_PKT_CONNECT_FAILED, MU_NET_PEER_NONE, NULL, 0u);
        }
    }

    /* Host accepts (new peers announced as LOCAL events). */
    if (net->listen_fd > 0) {
        uint32_t iter;
        for (iter = 0; iter < MU_NET_MAX_PEERS; ++iter) {
            struct sockaddr_in from;
            socklen_t from_len = sizeof(from);
            int fd = accept((int)(net->listen_fd - 1), (struct sockaddr *)&from, &from_len);
            uint8_t pid;
            if (fd < 0)
                break;
            if (!mu_net__set_nonblock(fd) || net->peer_count >= MU_NET_MAX_PEERS) {
                close(fd);
                continue;
            }
            mu_net__peer_add(net, ntohl(from.sin_addr.s_addr), 0u, fd + 1, now_ms);
            pid = (uint8_t)net->peer_id[net->peer_count - 1u];
            mu_net__push_local(net, MU_NET_PKT_PEER_JOINED, pid, &pid, 1u);
        }
    }

    /* Per-peer TCP: flush tx, then drain rx and reassemble packets. */
    for (i = net->peer_count; i-- > 0u;) {
        int fd;
        bool dead = false;
        if (net->peer_tcp_fd[i] <= 0)
            continue;
        fd = (int)(net->peer_tcp_fd[i] - 1);

        while (net->peer_tx_off[i] < net->peer_tx_len[i]) {
            ssize_t n = send(fd, net->peer_tx_buf[i] + net->peer_tx_off[i],
                             (size_t)(net->peer_tx_len[i] - net->peer_tx_off[i]), MSG_NOSIGNAL);
            if (n > 0) {
                net->peer_tx_off[i] = (uint16_t)(net->peer_tx_off[i] + (uint16_t)n);
                net->stats.bytes_out += (uint32_t)n;
                continue;
            }
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
                break;
            dead = true;
            break;
        }
        if (!dead && net->peer_tx_off[i] == net->peer_tx_len[i]) {
            net->peer_tx_off[i] = 0;
            net->peer_tx_len[i] = 0;
        }

        while (!dead) {
            uint16_t room = (uint16_t)(MU_NET_STREAM_BUF_BYTES - net->peer_rx_have[i]);
            ssize_t n;
            if (room == 0)
                break; /* unreachable for max-size packets; next extract frees */
            n = recv(fd, net->peer_rx_buf[i] + net->peer_rx_have[i], room, 0);
            if (n > 0) {
                net->peer_rx_have[i] = (uint16_t)(net->peer_rx_have[i] + (uint16_t)n);
                net->peer_last_seen_ms[i] = now_ms;
                net->stats.bytes_in += (uint32_t)n;
            } else if (n == 0) {
                dead = true;
                break;
            } else {
                if (errno != EAGAIN && errno != EWOULDBLOCK)
                    dead = true;
                break;
            }
            /* Extract every complete packet currently buffered. */
            while (net->peer_rx_have[i] >= MU_NET_WIRE_HDR_BYTES) {
                uint8_t *rx = net->peer_rx_buf[i];
                uint32_t len = mu_net__get_u16_le(rx + 12);
                uint32_t total = MU_NET_WIRE_HDR_BYTES + len;
                uint8_t type, from_id;
                uint32_t seq;
                if (rx[0] != 'N' || rx[1] != 'E' || rx[2] != 'T' || rx[3] != '1' ||
                    rx[4] != 1 || len > MU_NET_MAX_PAYLOAD) {
                    dead = true;
                    break;
                }
                if ((uint32_t)net->peer_rx_have[i] < total)
                    break;
                type = rx[5];
                from_id = rx[6];
                seq = mu_net__get_u32_le(rx + 8);
                /* Library handshake (still delivered to the app below). */
                if (type == MU_NET_PKT_HELLO && len >= 2u &&
                    net->role == MU_NET_ROLE_HOST) {
                    uint8_t welcome[4];
                    net->peer_udp_port[i] = mu_net__get_u16_le(rx + MU_NET_WIRE_HDR_BYTES);
                    welcome[0] = (uint8_t)net->peer_id[i];
                    welcome[1] = 0;
                    mu_net__put_u16_le(welcome + 2, net->udp_port);
                    mu_net_send_tcp(net, net->peer_id[i], MU_NET_PKT_WELCOME, welcome, 4u);
                } else if (type == MU_NET_PKT_WELCOME && len >= 4u &&
                           net->role == MU_NET_ROLE_GUEST) {
                    net->local_id = rx[MU_NET_WIRE_HDR_BYTES];
                    net->peer_udp_port[i] = mu_net__get_u16_le(rx + MU_NET_WIRE_HDR_BYTES + 2);
                }
                mu_net__push_inbox(net, type, MU_NET_CH_TCP,
                                   (uint8_t)net->peer_id[i], seq,
                                   rx + MU_NET_WIRE_HDR_BYTES, len);
                (void)from_id;
                if (total < (uint32_t)net->peer_rx_have[i])
                    memmove(rx, rx + total, (size_t)(net->peer_rx_have[i] - total));
                net->peer_rx_have[i] = (uint16_t)(net->peer_rx_have[i] - total);
                if (dead)
                    break;
            }
        }
        if (dead)
            mu_net__peer_remove(net, i, true);
    }

    /* UDP datagrams: resolve sender to a peer row, push to inbox. */
    if (net->udp_fd > 0) {
        uint32_t iter;
        for (iter = 0; iter < 32u; ++iter) {
            uint8_t buf[MU_NET_WIRE_MAX_BYTES];
            struct sockaddr_in from;
            socklen_t from_len = sizeof(from);
            ssize_t n = recvfrom((int)(net->udp_fd - 1), buf, sizeof(buf), 0,
                                 (struct sockaddr *)&from, &from_len);
            uint32_t ip;
            uint16_t port;
            uint32_t len;
            int32_t idx = -1;
            if (n < 0)
                break;
            if (n < (ssize_t)MU_NET_WIRE_HDR_BYTES || buf[0] != 'N' || buf[1] != 'E' ||
                buf[2] != 'T' || buf[3] != '1' || buf[4] != 1) {
                net->stats.packets_dropped++;
                continue;
            }
            len = mu_net__get_u16_le(buf + 12);
            if (len > MU_NET_MAX_PAYLOAD || (uint32_t)n != MU_NET_WIRE_HDR_BYTES + len) {
                net->stats.packets_dropped++;
                continue;
            }
            ip = ntohl(from.sin_addr.s_addr);
            port = ntohs(from.sin_port);
            for (i = 0; i < net->peer_count; ++i) {
                if (net->peer_ip[i] == ip && net->peer_udp_port[i] == port) {
                    idx = (int32_t)i;
                    break;
                }
            }
            if (idx < 0) {
                for (i = 0; i < net->peer_count; ++i) {
                    if (net->peer_ip[i] == ip && net->peer_udp_port[i] != 0) {
                        idx = (int32_t)i;
                        net->peer_udp_port[i] = port; /* adopt current source port */
                        break;
                    }
                }
            }
            if (idx < 0 && net->role == MU_NET_ROLE_HOST &&
                net->peer_count < MU_NET_MAX_PEERS) {
                uint8_t pid;
                idx = mu_net__peer_add(net, ip, port, 0, now_ms);
                pid = (uint8_t)net->peer_id[idx];
                mu_net__push_local(net, MU_NET_PKT_PEER_JOINED, pid, &pid, 1u);
            }
            if (idx < 0) {
                net->stats.packets_dropped++;
                continue;
            }
            net->peer_last_seen_ms[idx] = now_ms;
            net->peer_udp_seen[idx] = 1;
            net->stats.bytes_in += (uint32_t)n;
            mu_net__push_inbox(net, buf[5], MU_NET_CH_UDP, (uint8_t)net->peer_id[idx],
                               mu_net__get_u32_le(buf + 8),
                               buf + MU_NET_WIRE_HDR_BYTES, len);
        }
    }

    /* Timeouts: UDP-only peers (TCP peers surface EOF/reset instead;
       an idle TCP lobby peer must not be kicked). Hosts expire faster. */
    for (i = net->peer_count; i-- > 0u;) {
        if (net->peer_tcp_fd[i] <= 0 && net->peer_udp_seen[i] &&
            now_ms - net->peer_last_seen_ms[i] > MU_NET_PEER_TIMEOUT_MS)
            mu_net__peer_remove(net, i, true);
    }
    for (i = net->host_count; i-- > 0u;) {
        if (now_ms - net->host_last_seen_ms[i] > MU_NET_HOST_EXPIRY_MS)
            mu_net__host_remove(net, i);
    }

    return net->inbox_head - queued_at_start;
}

/* ------------------------------------------------------------------ */
/* app-side consume + accessors                                        */
/* ------------------------------------------------------------------ */

MU_INLINE bool mu_net_pop(mu_net * MU_RESTRICT net, mu_net_packet * MU_RESTRICT out)
{
    if (net->inbox_head == net->inbox_tail)
        return false;
    *out = net->inbox[net->inbox_tail & MU_NET_INBOX_MASK];
    net->inbox_tail++;
    return true;
}

MU_INLINE uint32_t mu_net_peer_count(const mu_net *net)
{
    return net->peer_count;
}

MU_INLINE uint32_t mu_net_peer_id_at(const mu_net *net, uint32_t dense_idx)
{
    return dense_idx < net->peer_count ? net->peer_id[dense_idx] : MU_NET_PEER_NONE;
}

MU_INLINE uint32_t mu_net_host_count(const mu_net *net)
{
    return net->host_count;
}

MU_INLINE mu_net_host_info mu_net_host_at(const mu_net *net, uint32_t dense_idx)
{
    mu_net_host_info info;
    memset(&info, 0, sizeof(info));
    if (dense_idx < net->host_count) {
        info.ip = net->host_ip[dense_idx];
        info.room_code = net->host_room_code[dense_idx];
        info.tcp_port = net->host_tcp_port[dense_idx];
        info.udp_port = net->host_udp_port[dense_idx];
    }
    return info;
}

MU_INLINE mu_net_stats mu_net_get_stats(const mu_net *net)
{
    return net->stats;
}

MU_END_EXTERN_C

#endif /* MU_NET_H */
