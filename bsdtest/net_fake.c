/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * A network that is not there, behind net_host.h: sockets only reach each other (127.x.x.x and our own 10.0.0.2), with
 * small buffers, connections that take a moment and a few names that resolve late. For the tests of bsd_h6.c, on a PC
 * and in QEMU. Built with THEA_H6 the clock is the processor's; on a PC the test moves it (fake_ms).
 */
#include <stdint.h>
#include "net_host.h"

#define SOCKETS     64
#define BUFFER      4096
#define QUEUE       16
#define OUR_ADDRESS 0x0a000002u

typedef struct {
    uint8_t used, type, listening, connected, connecting, peer_closed, shut_rd, shut_wr;
    int peer, error, queue[QUEUE], queued, backlog;
    net_addr_t local, remote;
    uint32_t due;
    uint32_t head, count;
    uint8_t rx[BUFFER];
    unsigned events;
} fake_t;

static fake_t f[SOCKETS];
static uint16_t next_port = 40000;
static uint32_t name_due;
static char name_asked[64];
int fake_open;                          /* sockets in use, for the test */

#ifdef THEA_H6
uint32_t net_time_ms(void)
{
    uint64_t v, hz;
    __asm__ volatile("isb; mrs %0, CNTVCT_EL0" : "=r"(v));
    __asm__ volatile("mrs %0, CNTFRQ_EL0" : "=r"(hz));
    return (uint32_t)(v / (hz / 1000));
}
#else
uint32_t fake_ms = 1000;
uint32_t net_time_ms(void) { return fake_ms; }
#endif

static int same(const char *a, const char *b)
{
    while (*a && *a == *b)
        a++, b++;
    return *a == *b;
}

int net_present(void) { return 1; }

void net_reset(void)
{
    for (int i = 0; i < SOCKETS; i++)
        f[i].used = 0;
    fake_open = 0;
    name_asked[0] = 0;
}

static int take(int type)
{
    for (int i = 0; i < SOCKETS; i++)
        if (!f[i].used) {
            uint8_t *p = (uint8_t *)&f[i];
            for (unsigned n = 0; n < sizeof f[i]; n++)
                p[n] = 0;
            f[i].used = 1;
            f[i].type = (uint8_t)type;
            f[i].peer = -1;
            fake_open++;
            return i;
        }
    return -NET_ENOBUFS;
}

int net_socket(int type)
{
    if (type == NET_RAW_ICMP)
        return -NET_EPROTONOSUPPORT;
    return take(type);
}

static void drop_peer(int h, int reset)
{
    if (f[h].peer >= 0) {
        fake_t *p = &f[f[h].peer];
        p->peer = -1;
        p->peer_closed = 1;
        if (reset) {
            p->error = NET_ECONNRESET;
            p->events |= NET_EV_ERROR;
        }
        p->events |= NET_EV_CLOSE;
        f[h].peer = -1;
    }
}

void net_close(int h)
{
    for (int i = 0; i < f[h].queued; i++) {
        drop_peer(f[h].queue[i], 1);
        f[f[h].queue[i]].used = 0;
        fake_open--;
    }
    drop_peer(h, 0);
    f[h].used = 0;
    fake_open--;
}

static int bound(int type, uint16_t port, int listening)
{
    for (int i = 0; i < SOCKETS; i++)
        if (f[i].used && f[i].type == type && f[i].local.port == port && (!listening || f[i].listening))
            return i;
    return -1;
}

int net_bind(int h, const net_addr_t *a)
{
    if (a->addr && a->addr != OUR_ADDRESS && a->addr >> 24 != 127)
        return -NET_EADDRNOTAVAIL;
    if (f[h].local.port)
        return -NET_EINVAL;
    if (a->port && bound(f[h].type, a->port, 0) >= 0)
        return -NET_EADDRINUSE;
    f[h].local = *a;
    if (!a->port)
        f[h].local.port = next_port++;
    return 0;
}

int net_listen(int h, int backlog)
{
    if (!f[h].local.port)
        f[h].local.port = next_port++;
    f[h].listening = 1;
    f[h].backlog = backlog < QUEUE ? backlog : QUEUE;
    return 0;
}

int net_accept(int h, net_addr_t *peer)
{
    if (!f[h].queued)
        return -NET_EWOULDBLOCK;
    int n = f[h].queue[0];
    for (int i = 1; i < f[h].queued; i++)
        f[h].queue[i - 1] = f[h].queue[i];
    f[h].queued--;
    if (peer)
        *peer = f[n].remote;
    return n;
}

int net_connect(int h, const net_addr_t *a)
{
    if (!f[h].local.port)
        f[h].local.port = next_port++;
    if (!f[h].local.addr)
        f[h].local.addr = a->addr >> 24 == 127 ? 0x7f000001u : OUR_ADDRESS;
    f[h].remote = *a;
    if (f[h].type == NET_UDP) {
        f[h].connected = 1;
        return 0;
    }
    f[h].connecting = 1;
    f[h].due = net_time_ms() + 20;
    return -NET_EINPROGRESS;
}

static void finish_connect(int h)
{
    fake_t *s = &f[h];
    int ours = s->remote.addr >> 24 == 127 || s->remote.addr == OUR_ADDRESS;
    int l = ours ? bound(NET_TCP, s->remote.port, 1) : -1, n;

    s->connecting = 0;
    s->events |= NET_EV_CONNECT;
    if (l < 0 || f[l].queued >= f[l].backlog || (n = take(NET_TCP)) < 0) {
        s->error = NET_ECONNREFUSED;
        return;
    }
    f[n].connected = 1;
    f[n].local = s->remote;
    f[n].remote = s->local;
    f[n].peer = h;
    s->peer = n;
    s->connected = 1;
    f[l].queue[f[l].queued++] = n;
    f[l].events |= NET_EV_READ;
}

static void put(fake_t *s, const uint8_t *p, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++)
        s->rx[(s->head + s->count + i) % BUFFER] = p[i];
    s->count += n;
    s->events |= NET_EV_READ;
}

int32_t net_send(int h, const void *data, uint32_t len, const net_addr_t *to)
{
    fake_t *s = &f[h];
    if (s->error) {
        int e = s->error;
        s->error = 0;
        return -e;
    }
    if (s->shut_wr)
        return -NET_EPIPE;
    if (s->type == NET_UDP) {
        if (!to && !s->connected)
            return -NET_EDESTADDRREQ;
        if (!s->local.port)
            s->local.port = next_port++;
        int d = bound(NET_UDP, to ? to->port : s->remote.port, 0);
        if (len > BUFFER - 8)
            return -NET_EMSGSIZE;
        if (d >= 0 && f[d].count + len + 8 <= BUFFER) {
            uint8_t head[8] = { (uint8_t)(len >> 8), (uint8_t)len, (uint8_t)(s->local.port >> 8), (uint8_t)s->local.port,
                                127, 0, 0, 1 };
            put(&f[d], head, 8);
            put(&f[d], data, len);
        }
        return (int32_t)len;
    }
    if (!s->connected)
        return -NET_ENOTCONN;
    if (s->peer < 0)
        return -NET_EPIPE;
    fake_t *p = &f[s->peer];
    uint32_t room = BUFFER - p->count;
    if (!room)
        return -NET_EWOULDBLOCK;
    if (len > room)
        len = room;
    put(p, data, len);
    return (int32_t)len;
}

static uint8_t at(const fake_t *s, uint32_t i) { return s->rx[(s->head + i) % BUFFER]; }

int32_t net_recv(int h, void *data, uint32_t len, uint32_t flags, net_addr_t *from)
{
    fake_t *s = &f[h];
    uint8_t *out = data;
    uint32_t skip = 0, have = s->count, gone = 0;

    if (s->type == NET_UDP) {
        if (!s->count)
            return -NET_EWOULDBLOCK;
        have = (uint32_t)at(s, 0) << 8 | at(s, 1);
        if (from) {
            from->port = (uint16_t)(at(s, 2) << 8 | at(s, 3));
            from->addr = 0x7f000001u;
        }
        skip = 8;
        gone = have + 8;
    } else {
        if (!s->count) {
            if (s->error) {
                int e = s->error;
                s->error = 0;
                return -e;
            }
            if (s->peer_closed || s->shut_rd)
                return 0;
            return s->connected ? -NET_EWOULDBLOCK : -NET_ENOTCONN;
        }
    }
    if (len > have)
        len = have;
    for (uint32_t i = 0; i < len; i++)
        out[i] = at(s, skip + i);
    if (!(flags & NET_PEEK)) {
        if (s->type != NET_UDP)
            gone = len;
        s->head = (s->head + gone) % BUFFER;
        s->count -= gone;
        if (s->peer >= 0)
            f[s->peer].events |= NET_EV_WRITE;
    }
    return (int32_t)len;
}

int net_shutdown(int h, int how)
{
    if (f[h].type == NET_TCP && !f[h].connected)
        return -NET_ENOTCONN;
    if (how != 1)
        f[h].shut_rd = 1;
    if (how != 0) {
        f[h].shut_wr = 1;
        if (f[h].peer >= 0) {
            f[f[h].peer].peer_closed = 1;
            f[f[h].peer].events |= NET_EV_CLOSE;
        }
    }
    return 0;
}

unsigned net_ready(int h)
{
    const fake_t *s = &f[h];
    unsigned r = 0;

    if (s->listening)
        return s->queued ? NET_READABLE : 0;
    if (s->count || s->error || s->peer_closed || s->shut_rd)
        r |= NET_READABLE;
    if (s->error || s->shut_wr || s->type == NET_UDP ||
        (s->connected && (s->peer < 0 || f[s->peer].count < BUFFER)))
        r |= NET_WRITABLE;
    return r;
}

int net_error(int h)
{
    int e = f[h].error;
    f[h].error = 0;
    return e;
}

uint32_t net_available(int h)
{
    if (f[h].type == NET_UDP)
        return f[h].count ? (uint32_t)at(&f[h], 0) << 8 | at(&f[h], 1) : 0;
    return f[h].count;
}

int net_name(int h, int peer, net_addr_t *a)
{
    if (peer && !f[h].connected)
        return -NET_ENOTCONN;
    *a = peer ? f[h].remote : f[h].local;
    return 0;
}

int net_setopt(int h, int option, int value) { (void)h; (void)option; (void)value; return 0; }
int net_getopt(int h, int option, int *value) { (void)h; (void)option; (void)value; return -NET_ENOPROTOOPT; }
uint32_t net_local_address(void) { return OUR_ADDRESS; }
const char *net_hostname(void) { return "a1200"; }

int net_resolve(const char *name, uint32_t *addr)
{
    int known = same(name, "example.test"), never = same(name, "never.test");
    unsigned i = 0;

    if (!same(name, name_asked)) {
        for (; name[i] && i < sizeof name_asked - 1; i++)
            name_asked[i] = name[i];
        name_asked[i] = 0;
        name_due = net_time_ms() + 30;
        return -NET_EINPROGRESS;
    }
    if (never || (int32_t)(net_time_ms() - name_due) < 0)
        return -NET_EINPROGRESS;
    if (!known)
        return -NET_HOST_NOT_FOUND;
    *addr = 0x0a000001u;
    return 0;
}

int net_reverse(uint32_t addr, char *name, uint32_t size)
{
    (void)addr; (void)name; (void)size;
    return -NET_HOST_NOT_FOUND;
}

void net_poll(void)
{
    static uint32_t told;

    for (int i = 0; i < SOCKETS; i++)
        if (f[i].used && f[i].connecting && f[i].remote.addr != 0x0a090909u && (int32_t)(net_time_ms() - f[i].due) >= 0)
            finish_connect(i);
    if (name_asked[0] && !same(name_asked, "never.test") && told != name_due &&
        (int32_t)(net_time_ms() - name_due) >= 0) {
        told = name_due;
        h6_bsd_resolved();
    }
    for (int i = 0; i < SOCKETS; i++)
        if (f[i].used && f[i].events) {
            unsigned e = f[i].events;
            f[i].events = 0;
            h6_bsd_event(i, e);
        }
}
