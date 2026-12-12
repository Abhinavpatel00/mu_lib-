/* test_net.c -- gate for mu/mu_net.h, loopback only.
 *
 * Two mu_net instances in one process play host/guest over 127.0.0.1:
 *   1. discovery: a crafted beacon datagram fills the guest host table;
 *   2. handshake: TCP connect -> HELLO{guest udp port} -> WELCOME{id};
 *   3. exchange:  host TCP START packet, guest UDP snapshot, host UDP back;
 *   4. leave:     guest closes -> host gets PEER_LEFT for peer 1.
 * IPv4 parse/format are checked against fixed vectors.
 */

#include "mu_net.h"

#include <stdio.h>
#include <time.h>

static int g_checks, g_fails;

static void check(int cond, const char *what)
{
    ++g_checks;
    if (!cond) {
        ++g_fails;
        printf("  FAIL %s\n", what);
    }
}

enum {
    TCP_PORT = 47831,
    HOST_UDP_PORT = 47832,
    GUEST_UDP_PORT = 47834,
    DISC_PORT = 47833,
    ROOM_CODE = 424242u,
    PKT_START = 128u,
    PKT_SNAPSHOT = 129u,
    PKT_HOSTSNAP = 130u
};

static mu_net g_host, g_guest;
static int g_found_host, g_guest_welcome, g_host_joined, g_host_hello;
static int g_got_start, g_got_snapshot, g_got_hostsnap, g_got_left;
static uint8_t g_start_payload[8];
static uint8_t g_snap_payload[16];
static uint8_t g_hostsnap_payload[4];
static uint32_t g_welcome_peer_id;
static int g_sent_snapshot, g_sent_hostsnap;

static void sleep_ms(uint32_t ms)
{
    struct timespec ts;
    ts.tv_sec = (time_t)(ms / 1000u);
    ts.tv_nsec = (long)(ms % 1000u) * 1000000L;
    nanosleep(&ts, NULL);
}

/* Drain one instance's inbox into the observed flags; react like a game. */
static void drain(mu_net *net, int is_host)
{
    mu_net_packet pkt;
    while (mu_net_pop(net, &pkt)) {
        if (!is_host) {
            if (pkt.type == MU_NET_PKT_HOST_FOUND)
                g_found_host = 1;
            if (pkt.type == MU_NET_PKT_WELCOME && pkt.len >= 4u) {
                g_guest_welcome = 1;
                g_welcome_peer_id = pkt.payload[0];
                check(mu_net__get_u16_le(pkt.payload + 2) == (uint16_t)HOST_UDP_PORT,
                      "welcome carries host udp port");
            }
            if (pkt.type == PKT_START && pkt.len == 8u) {
                g_got_start = 1;
                memcpy(g_start_payload, pkt.payload, 8u);
                if (!g_sent_snapshot) {
                    uint8_t snap[16];
                    uint32_t i;
                    for (i = 0; i < 16u; ++i)
                        snap[i] = (uint8_t)(0xA0u + i);
                    check(mu_net_send_udp(&g_guest, 0u, PKT_SNAPSHOT, snap, 16u),
                          "guest sends udp snapshot");
                    g_sent_snapshot = 1;
                }
            }
            if (pkt.type == PKT_HOSTSNAP && pkt.len == 4u) {
                g_got_hostsnap = 1;
                memcpy(g_hostsnap_payload, pkt.payload, 4u);
            }
        } else {
            if (pkt.type == MU_NET_PKT_PEER_JOINED && pkt.peer == 1u)
                g_host_joined = 1;
            if (pkt.type == MU_NET_PKT_HELLO && pkt.len >= 2u) {
                g_host_hello = 1;
                check(mu_net__get_u16_le(pkt.payload) == (uint16_t)GUEST_UDP_PORT,
                      "hello carries guest udp port");
                check(pkt.peer == 1u, "hello attributed to peer 1");
            }
            if (pkt.type == PKT_SNAPSHOT && pkt.len == 16u) {
                g_got_snapshot = 1;
                memcpy(g_snap_payload, pkt.payload, 16u);
                if (!g_sent_hostsnap) {
                    uint8_t pl[4] = { 9u, 8u, 7u, 6u };
                    check(mu_net_send_udp(&g_host, 1u, PKT_HOSTSNAP, pl, 4u),
                          "host sends udp back");
                    g_sent_hostsnap = 1;
                }
            }
            if (pkt.type == MU_NET_PKT_PEER_LEFT && pkt.peer == 1u)
                g_got_left = 1;
        }
    }
}

static void pump(void)
{
    uint64_t now = mu_net_now_ms();
    mu_net_poll(&g_host, now);
    mu_net_poll(&g_guest, now);
    drain(&g_host, 1);
    drain(&g_guest, 0);
}

static int pump_until(int (*done)(void), uint32_t timeout_ms, uint32_t beacon_hook_ms)
{
    uint64_t deadline = mu_net_now_ms() + timeout_ms;
    uint64_t next_hook = 0;
    while (!done()) {
        uint64_t now = mu_net_now_ms();
        if (now >= deadline)
            return 0;
        if (beacon_hook_ms && now >= next_hook) {
            next_hook = now + beacon_hook_ms;
            /* Craft the same beacon the host broadcasts, unicast to the
               guest's discovery socket (broadcast is not loopback-routed). */
            uint8_t beacon[12];
            struct sockaddr_in addr;
            int fd = socket(AF_INET, SOCK_DGRAM, 0);
            beacon[0] = 'M'; beacon[1] = 'U'; beacon[2] = 'H'; beacon[3] = 'B';
            mu_net__put_u32_le(beacon + 4, ROOM_CODE);
            mu_net__put_u16_le(beacon + 8, (uint16_t)TCP_PORT);
            mu_net__put_u16_le(beacon + 10, (uint16_t)HOST_UDP_PORT);
            mu_net__fill_addr(&addr, 0x7F000001u, (uint16_t)DISC_PORT);
            if (fd >= 0) {
                (void)sendto(fd, beacon, sizeof(beacon), 0, (struct sockaddr *)&addr, sizeof(addr));
                close(fd);
            }
        }
        pump();
        sleep_ms(1u);
    }
    return 1;
}

static int done_discovery(void) { return g_found_host && mu_net_host_count(&g_guest) >= 1u; }
static int done_handshake(void) { return g_guest_welcome && g_host_hello && g_host_joined; }
static int done_exchange(void) { return g_got_start && g_got_snapshot && g_got_hostsnap; }
static int done_left(void) { return g_got_left; }

int main(void)
{
    uint32_t ip = 0;
    char buf[16];
    mu_net_host_info info;
    uint8_t seed[8] = { 's', 'e', 'e', 'd', '1', '2', '3', '4' };
    uint32_t i;
    int ok_snap = 1, ok_start = 1;

    /* IPv4 helpers against fixed vectors. */
    check(mu_net_parse_ipv4("192.168.1.42", &ip) && ip == 0xC0A8012Au, "parse 192.168.1.42");
    check(mu_net_parse_ipv4("127.0.0.1", &ip) && ip == 0x7F000001u, "parse 127.0.0.1");
    check(!mu_net_parse_ipv4("256.0.0.1", &ip), "reject octet >255");
    check(!mu_net_parse_ipv4("1.2.3", &ip), "reject 3 octets");
    check(!mu_net_parse_ipv4("a.b.c.d", &ip), "reject letters");
    mu_net_format_ipv4(0xC0A8012Au, buf, sizeof(buf));
    check(strcmp(buf, "192.168.1.42") == 0, "format round trip");

    mu_net_init(&g_host);
    mu_net_init(&g_guest);
    check(mu_net_host_start(&g_host, ROOM_CODE, (uint16_t)TCP_PORT,
                            (uint16_t)HOST_UDP_PORT, (uint16_t)DISC_PORT),
          "host_start");
    check(mu_net_scan_start(&g_guest, (uint16_t)DISC_PORT), "scan_start");

    check(pump_until(done_discovery, 5000u, 200u), "discovery finds host");
    info = mu_net_host_at(&g_guest, 0u);
    check(info.ip == 0x7F000001u, "discovered ip is sender");
    check(info.room_code == ROOM_CODE, "discovered room code");
    check(info.tcp_port == (uint16_t)TCP_PORT && info.udp_port == (uint16_t)HOST_UDP_PORT,
          "discovered ports");

    check(mu_net_join(&g_guest, 0x7F000001u, (uint16_t)TCP_PORT, (uint16_t)GUEST_UDP_PORT),
          "join");
    check(pump_until(done_handshake, 5000u, 0u), "handshake completes");
    check(g_welcome_peer_id == 1u, "guest assigned peer id 1");
    check(mu_net_peer_count(&g_host) == 1u, "host sees one peer");

    check(mu_net_send_tcp(&g_host, 1u, PKT_START, seed, 8u), "host queues START");
    check(pump_until(done_exchange, 5000u, 0u), "packet exchange completes");
    for (i = 0; i < 8u; ++i)
        ok_start &= (g_start_payload[i] == seed[i]);
    for (i = 0; i < 16u; ++i)
        ok_snap &= (g_snap_payload[i] == (uint8_t)(0xA0u + i));
    check(ok_start, "START payload intact over TCP");
    check(ok_snap, "snapshot payload intact over UDP");
    check(g_hostsnap_payload[0] == 9u && g_hostsnap_payload[3] == 6u, "host UDP reply intact");

    mu_net_close(&g_guest);
    check(pump_until(done_left, 5000u, 0u), "host observes PEER_LEFT");
    check(mu_net_peer_count(&g_host) == 0u, "peer row swap-removed");

    mu_net_close(&g_host);
    printf("test_net: %d checks, %d failure(s)\n", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
