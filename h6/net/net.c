/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * The stack around lwIP: the Ethernet interface, DHCP or a static address, names, NTP, random numbers and the poll
 * loop. The sockets are in net_sock.c.
 */
#include <string.h>

#include "lwip/init.h"
#include "lwip/netif.h"
#include "lwip/etharp.h"
#include "lwip/dhcp.h"
#include "lwip/dns.h"
#include "lwip/pbuf.h"
#include "lwip/timeouts.h"
#include "lwip/apps/sntp.h"
#include "lwip/apps/mdns.h"
#include "lwip/priv/tcp_priv.h"
#include "netif/ethernet.h"

#include "net_frame.h"
#include "net_port.h"
#include "net_int.h"

#define RX_PER_POLL     16              /* so that a flood cannot hold the lock for ever */
#define UNIX_1978       252460800u
#define NTP_DEFAULT     "pool.ntp.org"

static struct netif eth;
static net_config_t cfg;
static uint32_t now_ms;
static int started;

static struct {
    uint32_t rx, tx, rx_dropped, tx_failed, syn_evicted;
} count;

/* ---- random numbers -------------------------------------------------------------------------------------------- */

static uint64_t rand_state, secret[2];

static uint64_t mix(void)
{
    uint64_t z = (rand_state += 0x9e3779b97f4a7c15ull);

    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
}

unsigned int net_random(void)
{
    rand_state ^= net_port_entropy() << 17;
    return (unsigned int)(mix() >> 16);
}

#define ROTL(x, b) (((x) << (b)) | ((x) >> (64 - (b))))
#define SIPROUND do { \
        v0 += v1; v1 = ROTL(v1, 13); v1 ^= v0; v0 = ROTL(v0, 32); \
        v2 += v3; v3 = ROTL(v3, 16); v3 ^= v2; \
        v0 += v3; v3 = ROTL(v3, 21); v3 ^= v0; \
        v2 += v1; v1 = ROTL(v1, 17); v1 ^= v2; v2 = ROTL(v2, 32); \
    } while (0)

/* initial sequence numbers as RFC 6528 has them: a clock plus a keyed hash (SipHash) of the connection */
u32_t net_tcp_isn(const ip_addr_t *local_ip, u16_t local_port, const ip_addr_t *remote_ip, u16_t remote_port)
{
    uint64_t v0 = secret[0] ^ 0x736f6d6570736575ull, v1 = secret[1] ^ 0x646f72616e646f6dull;
    uint64_t v2 = secret[0] ^ 0x6c7967656e657261ull, v3 = secret[1] ^ 0x7465646279746573ull;
    uint64_t m[2];

    m[0] = (uint64_t)ip4_addr_get_u32(ip_2_ip4(local_ip)) << 32 | ip4_addr_get_u32(ip_2_ip4(remote_ip));
    m[1] = (uint64_t)local_port << 16 | remote_port;
    for (int i = 0; i < 2; i++) {
        v3 ^= m[i];
        SIPROUND; SIPROUND;
        v0 ^= m[i];
    }
    v2 ^= 0xff;
    SIPROUND; SIPROUND; SIPROUND; SIPROUND;
    return (u32_t)(v0 ^ v1 ^ v2 ^ v3) + now_ms * 250u;
}

/* ---- time ------------------------------------------------------------------------------------------------------ */

u32_t sys_now(void)
{
    return now_ms;
}

uint32_t net_now_ms(void)
{
    return now_ms;
}

static uint32_t unix_now, unix_at;      /* the time, and the now_ms it was that at */
static int time_known, time_new, ntp_running;
static char ntp_name[64];

void net_ntp_received(unsigned int unix_seconds, unsigned int microseconds)
{
    unix_now = unix_seconds;
    unix_at = now_ms - microseconds / 1000;
    time_known = time_new = 1;
}

static void time_advance(void)
{
    uint32_t whole = (now_ms - unix_at) / 1000;

    if (time_known && (int32_t)(now_ms - unix_at) > 0) {
        unix_now += whole;
        unix_at += whole * 1000;
    }
}

int ns_time(uint32_t *unix_seconds)
{
    int result = -NS_EWOULDBLOCK;

    net_port_lock();
    time_advance();
    if (time_known) {
        *unix_seconds = unix_now;
        result = 0;
    }
    net_port_unlock();
    return result;
}

int ns_time_take(void)
{
    net_port_lock();
    int taken = time_new;
    time_new = 0;
    net_port_unlock();
    return taken;
}

uint32_t ns_time_amiga(uint32_t unix_seconds, int minutes_east_of_utc)
{
    return unix_seconds - UNIX_1978 + (uint32_t)(minutes_east_of_utc * 60);
}

static void ntp_stop(void)
{
    if (ntp_running)
        sntp_stop();
    ntp_running = 0;
}

static void ntp_run(void)
{
    int wanted = net_lan_up() && strcmp(cfg.ntp, "-") != 0;

    if (wanted == ntp_running)
        return;
    if (!wanted) {
        ntp_stop();
        return;
    }
    for (u8_t i = 1; i < SNTP_MAX_SERVERS; i++)
        if (cfg.ntp[0])
            sntp_setserver(i, NULL);
    memcpy(ntp_name, cfg.ntp[0] ? cfg.ntp : NTP_DEFAULT,
           cfg.ntp[0] ? sizeof ntp_name : sizeof NTP_DEFAULT);
    sntp_setoperatingmode(SNTP_OPMODE_POLL);
    /* with no server configured, one the DHCP server gave earlier stays */
    if (cfg.ntp[0] || ip_addr_isany_val(*sntp_getserver(0)))
        sntp_setservername(0, ntp_name);
    sntp_init();
    ntp_running = 1;
}

/* ---- names ----------------------------------------------------------------------------------------------------- */

#define LOOKUPS 6

enum { LOOKUP_FREE, LOOKUP_PENDING, LOOKUP_DONE, LOOKUP_FAILED };

static struct {
    int state;
    uint32_t ip, at;
    char name[DNS_MAX_NAME_LENGTH];
} lookup[LOOKUPS];

static uint32_t lookups_done;

uint32_t ns_lookups_done(void)
{
    return lookups_done;
}

static void found(const char *name, const ip_addr_t *address, void *arg)
{
    int i = (int)(uintptr_t)arg;

    (void)name;
    if (lookup[i].state != LOOKUP_PENDING)
        return;
    lookup[i].state = address ? LOOKUP_DONE : LOOKUP_FAILED;
    lookup[i].ip = address ? lwip_ntohl(ip4_addr_get_u32(ip_2_ip4(address))) : 0;
    lookup[i].at = now_ms;
    lookups_done++;
}

static int resolve(const char *name, uint32_t *ip)
{
    ip4_addr_t address;
    ip_addr_t result;
    size_t length = 0;
    int slot = -1;

    while (length < DNS_MAX_NAME_LENGTH && name[length])
        length++;
    if (!length || length == DNS_MAX_NAME_LENGTH)
        return -NS_EINVAL;
    if (ip4addr_aton(name, &address)) {
        *ip = lwip_ntohl(ip4_addr_get_u32(&address));
        return 0;
    }
    if (!strcmp(name, "localhost")) {
        *ip = 0x7f000001;
        return 0;
    }
    for (int i = 0; i < LOOKUPS; i++) {
        if (lookup[i].state == LOOKUP_FREE || strcmp(lookup[i].name, name))
            continue;
        if (lookup[i].state == LOOKUP_PENDING)
            return -NS_EINPROGRESS;
        int failed = lookup[i].state == LOOKUP_FAILED;
        lookup[i].state = LOOKUP_FREE;
        if (failed)
            return -NS_EHOSTUNREACH;
        *ip = lookup[i].ip;
        return 0;
    }
    if (!net_lan_up())
        return -NS_ENETDOWN;
    /* a free slot, or else the oldest answer nobody came for */
    for (int i = 0; i < LOOKUPS; i++) {
        if (lookup[i].state == LOOKUP_PENDING)
            continue;
        if (slot < 0 || lookup[i].state == LOOKUP_FREE ||
            (lookup[slot].state != LOOKUP_FREE && (int32_t)(lookup[i].at - lookup[slot].at) < 0))
            slot = i;
    }
    if (slot < 0)
        return -NS_ENOBUFS;

    memcpy(lookup[slot].name, name, length + 1);
    lookup[slot].state = LOOKUP_PENDING;
    err_t err = dns_gethostbyname(lookup[slot].name, &result, found, (void *)(uintptr_t)slot);
    if (err == ERR_INPROGRESS)
        return -NS_EINPROGRESS;
    lookup[slot].state = LOOKUP_FREE;
    if (err == ERR_OK) {
        *ip = lwip_ntohl(ip4_addr_get_u32(ip_2_ip4(&result)));
        return 0;
    }
    return err == ERR_MEM ? -NS_ENOBUFS : err == ERR_ARG ? -NS_EINVAL : -NS_EHOSTUNREACH;
}

int ns_resolve(const char *name, uint32_t *ip)
{
    net_port_lock();
    int result = resolve(name, ip);
    net_port_unlock();
    return result;
}

/* ---- the interface --------------------------------------------------------------------------------------------- */

static uint8_t tx_frame[NET_FRAME_MAX], rx_frame[NET_FRAME_MAX];

static err_t link_output(struct netif *netif, struct pbuf *p)
{
    (void)netif;
    if (p->tot_len < ETH_PAD_SIZE || p->tot_len - ETH_PAD_SIZE > NET_FRAME_MAX)
        return ERR_ARG;
    u16_t length = pbuf_copy_partial(p, tx_frame, p->tot_len - ETH_PAD_SIZE, ETH_PAD_SIZE);
    if (net_eth_send(tx_frame, length)) {
        count.tx_failed++;
        return ERR_IF;
    }
    count.tx++;
    return ERR_OK;
}

static err_t interface_init(struct netif *netif)
{
    netif->name[0] = 'e';
    netif->name[1] = 'n';
    netif->output = etharp_output;
    netif->linkoutput = link_output;
    netif->mtu = 1500;
    netif->hwaddr_len = ETH_HWADDR_LEN;
    net_eth_mac(netif->hwaddr);
    netif->flags = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP | NETIF_FLAG_ETHERNET | NETIF_FLAG_IGMP;
    return ERR_OK;
}

int net_lan_up(void)
{
    return cfg.lan && netif_is_up(&eth) && netif_is_link_up(&eth) && !ip4_addr_isany_val(*netif_ip4_addr(&eth));
}

int net_is_local(uint32_t ip)
{
    return ip >> 24 == 127 || (ip && ip == lwip_ntohl(ip4_addr_get_u32(netif_ip4_addr(&eth))));
}

static void set_address(uint32_t ip, uint32_t mask, uint32_t gateway)
{
    ip4_addr_t a, m, g;

    ip4_addr_set_u32(&a, lwip_htonl(ip));
    ip4_addr_set_u32(&m, lwip_htonl(mask));
    ip4_addr_set_u32(&g, lwip_htonl(gateway));
    netif_set_addr(&eth, &a, &m, &g);
}

static void set_dns(int index, uint32_t ip)
{
    ip_addr_t address;

    ip_addr_set_ip4_u32(&address, lwip_htonl(ip));
    dns_setserver((u8_t)index, &address);
}

/* the address set by hand, and its name servers */
static void own_address(void)
{
    set_address(cfg.ip, cfg.mask, cfg.gateway);
    for (int i = 0; i < DNS_MAX_SERVERS; i++)
        set_dns(i, cfg.dns[i]);
}

static void configure(const net_config_t *config)
{
    ntp_stop();
    if (netif_dhcp_data(&eth))
        dhcp_release_and_stop(&eth);
    set_address(0, 0, 0);
    netif_set_down(&eth);
    for (int i = 0; i < DNS_MAX_SERVERS; i++)
        set_dns(i, 0);
    for (u8_t i = 0; i < SNTP_MAX_SERVERS; i++)
        sntp_setserver(i, NULL);

    cfg = *config;
    cfg.hostname[sizeof cfg.hostname - 1] = 0;
    cfg.ntp[sizeof cfg.ntp - 1] = 0;
    if (!cfg.hostname[0])
        memcpy(cfg.hostname, "a1200", 6);
    netif_set_hostname(&eth, cfg.hostname);
    mdns_resp_rename_netif(&eth, cfg.hostname);        /* the same name, as name.local */
    sntp_servermode_dhcp(!cfg.ntp[0]);
    if (!cfg.lan)
        return;

    netif_set_up(&eth);
    if (cfg.dhcp) {
        dhcp_start(&eth);
    } else {
        own_address();
    }
}

void ns_ntp(const char *server)
{
    uint32_t i = 0;

    net_port_lock();
    ntp_stop();
    for (; server[i] && i < sizeof cfg.ntp - 1; i++)
        cfg.ntp[i] = server[i];
    cfg.ntp[i] = 0;
    sntp_servermode_dhcp(!cfg.ntp[0]);
    net_port_unlock();
}

void ns_configure(const net_config_t *config)
{
    net_port_lock();
    configure(config);
    net_sock_sweep();
    net_port_unlock();
}

void ns_init(const net_config_t *config, uint64_t seed, uint32_t now)
{
    net_port_lock();
    now_ms = now;
    rand_state = seed ^ net_port_entropy();
    secret[0] = mix() ^ net_port_entropy();
    secret[1] = mix();
    if (!started) {
        lwip_init();
        net_sock_init();
        netif_add_noaddr(&eth, NULL, interface_init, ethernet_input);
        netif_set_default(&eth);
        mdns_resp_init();
        mdns_resp_add_netif(&eth, "a1200");
        started = 1;
    }
    configure(config);
    net_port_unlock();
}

/*
 * A SYN flood would otherwise fill the half-open places and keep them for 20 seconds each, shutting real callers out.
 * So when they are full, a new SYN pushes out the oldest one; a real caller only has to answer within the time the
 * flood takes to go round once.
 */
static void make_room_for_syn(const uint8_t *f, uint32_t length)
{
    if (length < 14 + 20 + 20 || f[12] != 0x08 || f[13] != 0x00 || f[14] >> 4 != 4 || f[14 + 9] != IP_PROTO_TCP)
        return;
    uint32_t header = (f[14] & 15) * 4u;
    if (header < 20 || 14 + header + 20 > length)
        return;
    const uint8_t *tcp = f + 14 + header;
    if ((tcp[13] & 0x17) != 0x02)       /* SYN, without ACK, RST or FIN */
        return;
    u16_t from = (u16_t)(tcp[0] << 8 | tcp[1]), to = (u16_t)(tcp[2] << 8 | tcp[3]);
    u32_t source;
    memcpy(&source, f + 14 + 12, 4);

    struct tcp_pcb *oldest = NULL;
    int half_open = 0;
    for (struct tcp_pcb *pcb = tcp_active_pcbs; pcb; pcb = pcb->next) {
        if (pcb->state != SYN_RCVD)
            continue;
        if (pcb->local_port == to && pcb->remote_port == from && ip4_addr_get_u32(ip_2_ip4(&pcb->remote_ip)) == source)
            return;                     /* the same one again */
        half_open++;
        oldest = pcb;                   /* new ones go in at the front */
    }
    if (half_open < NET_HALF_OPEN)
        return;
    for (struct tcp_pcb_listen *l = tcp_listen_pcbs.listen_pcbs; l; l = l->next)
        if (l->local_port == to) {
            tcp_abort(oldest);
            count.syn_evicted++;
            return;
        }
}

static void receive(void)
{
    for (int n = 0; n < RX_PER_POLL; n++) {
        uint32_t length = net_eth_recv(rx_frame, sizeof rx_frame);

        if (!length)
            return;
        if (!cfg.lan || length < 14 || length > sizeof rx_frame) {
            count.rx_dropped++;
            continue;
        }
        /* nothing from the wire may claim to be, or be for, the loopback network */
        if (length >= 34 && rx_frame[12] == 0x08 && rx_frame[13] == 0x00 &&
            (rx_frame[14 + 12] == 127 || rx_frame[14 + 16] == 127)) {
            count.rx_dropped++;
            continue;
        }
        make_room_for_syn(rx_frame, length);

        struct pbuf *p = pbuf_alloc(PBUF_RAW, (u16_t)(length + ETH_PAD_SIZE), PBUF_POOL);
        if (!p) {
            count.rx_dropped++;
            PBUF_CHECK_FREE_OOSEQ();
            continue;
        }
        pbuf_take_at(p, rx_frame, (u16_t)length, ETH_PAD_SIZE);
        count.rx++;
        if (eth.input(p, &eth) != ERR_OK)
            pbuf_free(p);
        net_sock_sweep();
    }
}

static uint32_t announced;              /* the address mDNS last spoke of */

void ns_poll(uint32_t now)
{
    net_port_lock();
    now_ms = now;
    time_advance();

    int link = net_eth_link();
    if (link && !netif_is_link_up(&eth)) {
        net_eth_mac(eth.hwaddr);
        netif_set_link_up(&eth);
        /* a lease from before the link went away may be for a different network now: never just renew it */
        if (cfg.lan && cfg.dhcp)
            dhcp_start(&eth);
        else if (cfg.lan)
            own_address();                  /* the link's going took it away */
    } else if (!link && netif_is_link_up(&eth)) {
        if (netif_dhcp_data(&eth))
            dhcp_release_and_stop(&eth);
        set_address(0, 0, 0);
        netif_set_link_down(&eth);
    }

    /* a new address: say who is there */
    if (ip4_addr_get_u32(netif_ip4_addr(&eth)) != announced) {
        announced = ip4_addr_get_u32(netif_ip4_addr(&eth));
        if (announced)
            mdns_resp_announce(&eth);
    }

    receive();
    sys_check_timeouts();
    net_sock_sweep();
    netif_poll_all();                   /* loopback */
    net_sock_sweep();
    PBUF_CHECK_FREE_OOSEQ();
    net_sock_tick();

    /* configured name servers win over what DHCP brought */
    if (cfg.lan && cfg.dhcp)
        for (int i = 0; i < DNS_MAX_SERVERS; i++)
            if (cfg.dns[i] && lwip_ntohl(ip4_addr_get_u32(ip_2_ip4(dns_getserver((u8_t)i)))) != cfg.dns[i])
                set_dns(i, cfg.dns[i]);
    ntp_run();
    net_port_unlock();
}

void ns_status(net_status_t *s)
{
    net_port_lock();
    memset(s, 0, sizeof *s);
    s->lan = cfg.lan;
    s->link = netif_is_link_up(&eth) != 0;
    s->up = net_lan_up();
    s->dhcp = cfg.dhcp;
    memcpy(s->mac, eth.hwaddr, 6);
    s->ip = lwip_ntohl(ip4_addr_get_u32(netif_ip4_addr(&eth)));
    s->mask = lwip_ntohl(ip4_addr_get_u32(netif_ip4_netmask(&eth)));
    s->gateway = lwip_ntohl(ip4_addr_get_u32(netif_ip4_gw(&eth)));
    for (int i = 0; i < 2; i++)
        s->dns[i] = lwip_ntohl(ip4_addr_get_u32(ip_2_ip4(dns_getserver((u8_t)i))));
    s->rx_frames = count.rx;
    s->tx_frames = count.tx;
    s->rx_dropped = count.rx_dropped;
    s->tx_failed = count.tx_failed;
    s->syn_evicted = count.syn_evicted;
    s->sockets = net_sock_count();
    net_port_unlock();
}
