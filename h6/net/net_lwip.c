/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * h6/net_host.h, what bsdsocket.library asks of a TCP/IP stack, on the socket layer in net.h. Takes the place of
 * h6/net_none.c. A handle is a net.h socket. All of it runs where net_host.h says: one call at a time, and events
 * only out of net_poll().
 */
#include <stddef.h>

#include "net_host.h"
#include "net.h"
#include "net_port.h"
#include "net_lwip.h"
#include "lwip/opt.h"           /* TCP_WND and friends, for net_getopt() */

#define POLL_EVERY_US   100     /* the machine's loop comes round far more often than there is anything to do */

static net_config_t config;
static int started;
static uint32_t lookups_seen;
static uint8_t extra[NET_SOCKETS];              /* options net.h does not keep: bit 0 broadcast, bit 1 linger */
static int linger[NET_SOCKETS];

void h6_net_configure(const net_config_t *settings)
{
    config = *settings;
    if (started)
        ns_configure(&config);
    else if (config.lan) {
        ns_init(&config, net_port_entropy(), net_port_ms());
        started = 1;
    }
}

int h6_net_time(int minutes_east_of_utc, uint32_t *amiga_seconds)
{
    uint32_t unix_seconds;

    if (!started || !ns_time_take() || ns_time(&unix_seconds))
        return 0;
    *amiga_seconds = ns_time_amiga(unix_seconds, minutes_east_of_utc);
    return 1;
}

int net_present(void)
{
    return started && config.lan;
}

void net_reset(void)
{
    if (started)
        ns_reset_sockets();
}

uint32_t net_time_ms(void)
{
    return net_port_ms();
}

void net_poll(void)
{
    static uint64_t last;

    if (!started)
        return;
#ifdef __aarch64__
    uint64_t now, hz;
    __asm__ volatile("mrs %0, CNTPCT_EL0; mrs %1, CNTFRQ_EL0" : "=r"(now), "=r"(hz));
    if (now - last < hz / (1000000 / POLL_EVERY_US))
        return;
    last = now;
#else
    (void)last;
#endif
    ns_poll(net_port_ms());

    uint32_t which = ns_take_events();
    for (int h = 0; which; h++, which >>= 1) {
        if (!(which & 1))
            continue;
        uint32_t what = ns_events(h);           /* the NS_EV_ bits are the NET_EV_ ones */
        if (what)
            h6_bsd_event(h, what);
    }
    if (ns_lookups_done() != lookups_seen) {
        lookups_seen = ns_lookups_done();
        h6_bsd_resolved();
    }
}

static void fresh(int h)
{
    extra[h] = 0;
    linger[h] = -1;
}

int net_socket(int type)
{
    if (!started)
        return -NET_ENETDOWN;
    if (type != NET_TCP && type != NET_UDP)
        return -NET_EPROTONOSUPPORT;
    int h = ns_socket(type == NET_TCP ? NS_STREAM : NS_DGRAM);
    if (h >= 0)
        fresh(h);
    return h;
}

void net_close(int h)
{
    ns_close(h);
}

int net_bind(int h, const net_addr_t *a)
{
    return ns_bind(h, a->addr, a->port);
}

int net_listen(int h, int backlog)
{
    return ns_listen(h, backlog);
}

int net_accept(int h, net_addr_t *peer)
{
    uint32_t ip = 0;
    uint16_t port = 0;
    int n = ns_accept(h, &ip, &port);

    if (n >= 0) {
        extra[n] = extra[h];
        linger[n] = linger[h];
        if (peer) {
            peer->addr = ip;
            peer->port = port;
        }
    }
    return n;
}

int net_connect(int h, const net_addr_t *a)
{
    return ns_connect(h, a->addr, a->port);
}

int32_t net_send(int h, const void *data, uint32_t len, const net_addr_t *to)
{
    return to ? ns_sendto(h, data, len, to->addr, to->port) : ns_send(h, data, len);
}

int32_t net_recv(int h, void *data, uint32_t len, uint32_t flags, net_addr_t *from)
{
    uint32_t ip = 0;
    uint16_t port = 0;
    int n = ns_recvfrom(h, data, len, flags & NET_PEEK ? NS_PEEK : 0, &ip, &port);

    if (n >= 0 && from) {
        from->addr = ip;
        from->port = port;
    }
    return n;
}

int net_shutdown(int h, int how)
{
    return ns_shutdown(h, how);
}

unsigned net_ready(int h)
{
    uint32_t r = ns_ready(h);

    /* an error is read through recv(); NET_EXCEPT is for out-of-band data, which there is none of */
    return (r & NS_RD ? NET_READABLE : 0) | (r & NS_WR ? NET_WRITABLE : 0);
}

int net_error(int h)
{
    return ns_error(h);
}

uint32_t net_available(int h)
{
    int n = ns_available(h);

    return n > 0 ? (uint32_t)n : 0;
}

int net_name(int h, int peer, net_addr_t *a)
{
    uint32_t ip = 0;
    uint16_t port = 0;
    int result = peer ? ns_getpeername(h, &ip, &port) : ns_getsockname(h, &ip, &port);

    if (!result) {
        a->addr = !ip && !peer ? net_local_address() : ip;
        a->port = port;
    }
    return result;
}

/* the handle is open: getopt() of an option net.h keeps says so */
static int open_handle(int h)
{
    return ns_getopt(h, NS_OPT_NODELAY) >= 0;
}

int net_setopt(int h, int option, int value)
{
    if (!open_handle(h))
        return -NET_EBADF;
    switch (option) {
    case NET_OPT_REUSEADDR:
        return ns_setopt(h, NS_OPT_REUSEADDR, value);
    case NET_OPT_KEEPALIVE:
        return ns_setopt(h, NS_OPT_KEEPALIVE, value);
    case NET_OPT_NODELAY:
        return ns_setopt(h, NS_OPT_NODELAY, value);
    case NET_OPT_LINGER:                        /* only "reset at once" differs from closing in the background */
        linger[h] = value;
        return ns_setopt(h, NS_OPT_LINGER0, value == 0);
    case NET_OPT_BROADCAST:                     /* sending to a broadcast address needs no leave here */
        extra[h] = value != 0;
        return 0;
    case NET_OPT_SNDBUF: case NET_OPT_RCVBUF: case NET_OPT_TTL: case NET_OPT_TOS: case NET_OPT_MAXSEG:
        return 0;                               /* fixed sizes */
    default:
        return -NET_ENOPROTOOPT;
    }
}

int net_getopt(int h, int option, int *value)
{
    if (!open_handle(h))
        return -NET_EBADF;
    switch (option) {
    case NET_OPT_REUSEADDR:     *value = ns_getopt(h, NS_OPT_REUSEADDR); break;
    case NET_OPT_KEEPALIVE:     *value = ns_getopt(h, NS_OPT_KEEPALIVE); break;
    case NET_OPT_NODELAY:       *value = ns_getopt(h, NS_OPT_NODELAY); break;
    case NET_OPT_LINGER:        *value = linger[h]; break;
    case NET_OPT_BROADCAST:     *value = extra[h]; break;
    case NET_OPT_SNDBUF:        *value = TCP_SND_BUF; break;
    case NET_OPT_RCVBUF:        *value = TCP_WND; break;
    case NET_OPT_TTL:           *value = IP_DEFAULT_TTL; break;
    case NET_OPT_TOS:           *value = 0; break;
    case NET_OPT_MAXSEG:        *value = TCP_MSS; break;
    default:                    return -NET_ENOPROTOOPT;
    }
    return 0;
}

uint32_t net_local_address(void)
{
    net_status_t status;

    if (!started)
        return 0;
    ns_status(&status);
    return status.up ? status.ip : 0;
}

const char *net_hostname(void)
{
    return config.hostname[0] ? config.hostname : "a1200";
}

int net_resolve(const char *name, uint32_t *addr)
{
    if (!started)
        return -NET_TRY_AGAIN;
    int result = ns_resolve(name, addr);
    switch (result) {
    case 0:                     return 0;
    case -NS_EINPROGRESS:       return -NET_EINPROGRESS;
    case -NS_EHOSTUNREACH:      return -NET_HOST_NOT_FOUND;     /* lwIP does not say which of no name and no answer */
    case -NS_EINVAL:            return -NET_NO_RECOVERY;
    default:                    return -NET_TRY_AGAIN;
    }
}

int net_reverse(uint32_t addr, char *name, uint32_t name_size)
{
    (void)addr;
    (void)name;
    (void)name_size;
    return -NET_HOST_NOT_FOUND;                 /* no reverse lookups in lwIP */
}
