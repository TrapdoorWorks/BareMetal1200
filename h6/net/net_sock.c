/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * The socket layer over lwIP's raw API. Each TCP socket receives into a ring of its own as large as its window, so
 * an idle or hostile connection never holds packet buffers the others need, and reading is what opens the window
 * again. A UDP socket's ring holds whole datagrams, each behind an eight byte header.
 */
#include <string.h>

#include "lwip/tcp.h"
#include "lwip/udp.h"
#include "lwip/pbuf.h"
#include "lwip/priv/tcp_priv.h"

#include "net_port.h"
#include "net_int.h"

#define CONNS           (NET_SOCKETS + NET_PENDING)
#define RING            TCP_WND
#define NONE            (-1)
#define PENDING_MS      60000u          /* connected but never accepted */
#define CLOSING_MS      60000u          /* closed, and the other end has taken nothing more for this long */
#define CLOSING         (NET_SOCKETS + NET_PENDING)
#define UDP_SEND_MAX    8192u

enum { IDLE, LISTENING, CONNECTING, CONNECTED, DEAD };

typedef struct {
    uint8_t used, type, state;
    uint8_t eof, shut_rd, shut_wr, opts, happened;      /* happened: NS_EV_* not yet asked for */
    uint8_t kept;                       /* the machine's own, not the Amiga's: a reset leaves it (ns_keep) */
    uint8_t backlog, npending, pending[NET_PENDING];     /* a listener's */
    int sock, listener;                 /* NONE while waiting for accept(), and the listener it waits on */
    int err;
    struct tcp_pcb *tcp;                /* for a listener, the smaller listening PCB */
    struct udp_pcb *udp;
    uint32_t remote_ip, since;
    uint16_t remote_port, local_port;
    uint32_t local_ip;
    uint32_t head, fill;
    uint8_t ring[RING];
} conn_t;

static conn_t conns[CONNS];
static conn_t *sockets[NET_SOCKETS];
static uint32_t events;

static struct {
    struct tcp_pcb *pcb;
    uint32_t until, acked;
} closing[CLOSING];

#define BIT(option) (1u << (option))

void net_sock_init(void)
{
    memset(conns, 0, sizeof conns);
    memset(sockets, 0, sizeof sockets);
    memset(closing, 0, sizeof closing);
    events = 0;
}

static void event(conn_t *c, unsigned what)
{
    c->happened |= (uint8_t)what;
    if (c->sock != NONE)
        events |= 1u << c->sock;
}

static conn_t *lookup(int s)
{
    return s >= 0 && s < NET_SOCKETS ? sockets[s] : NULL;
}

static conn_t *new_conn(int type)
{
    for (int i = 0; i < CONNS; i++) {
        conn_t *c = &conns[i];
        if (c->used)
            continue;
        memset(c, 0, sizeof *c - sizeof c->ring);
        c->used = 1;
        c->type = (uint8_t)type;
        c->sock = c->listener = NONE;
        if (type == NS_STREAM)
            c->opts = BIT(NS_OPT_KEEPALIVE) | BIT(NS_OPT_REUSEADDR);
        return c;
    }
    return NULL;
}

static int free_socket(void)
{
    for (int i = 0; i < NET_SOCKETS; i++)
        if (!sockets[i])
            return i;
    return NONE;
}

/* ---- the ring -------------------------------------------------------------------------------------------------- */

static void ring_put(conn_t *c, const void *data, uint32_t length)
{
    uint32_t at = (c->head + c->fill) % RING;
    uint32_t first = length < RING - at ? length : RING - at;

    memcpy(c->ring + at, data, first);
    memcpy(c->ring, (const uint8_t *)data + first, length - first);
    c->fill += length;
}

static void ring_put_pbuf(conn_t *c, struct pbuf *p)
{
    for (struct pbuf *q = p; q; q = q->next) {
        ring_put(c, q->payload, q->len);
        if (q->len == q->tot_len)
            break;
    }
}

static void ring_read(const conn_t *c, uint32_t skip, void *data, uint32_t length)
{
    uint32_t at = (c->head + skip) % RING;
    uint32_t first = length < RING - at ? length : RING - at;

    memcpy(data, c->ring + at, first);
    memcpy((uint8_t *)data + first, c->ring, length - first);
}

static void ring_drop(conn_t *c, uint32_t length)
{
    c->head = (c->head + length) % RING;
    c->fill -= length;
}

/* the window opens again by what has been taken out */
static void received(conn_t *c, uint32_t length)
{
    while (c->tcp && length) {
        u16_t step = length > 0xffff ? 0xffff : (u16_t)length;
        tcp_recved(c->tcp, step);
        length -= step;
    }
}

/* ---- letting go ------------------------------------------------------------------------------------------------ */

static void silence(struct tcp_pcb *pcb)
{
    tcp_arg(pcb, NULL);
    tcp_recv(pcb, NULL);
    tcp_sent(pcb, NULL);
    tcp_err(pcb, NULL);
}

static void unqueue(conn_t *c)
{
    if (c->listener == NONE)
        return;
    conn_t *l = &conns[c->listener];
    int index = (int)(c - conns);

    for (int i = 0; i < l->npending; i++)
        if (l->pending[i] == index) {
            l->npending--;
            for (; i < l->npending; i++)
                l->pending[i] = l->pending[i + 1];
            break;
        }
    c->listener = NONE;
}

/* a PCB the application is done with, but which still has something to send or hear */
static void linger(struct tcp_pcb *pcb)
{
    int slot = 0;

    for (int i = 0; i < CLOSING; i++) {
        if (!closing[i].pcb) {
            slot = i;
            break;
        }
        if ((int32_t)(closing[i].until - closing[slot].until) < 0)
            slot = i;
    }
    if (closing[slot].pcb) {
        struct tcp_pcb *old = closing[slot].pcb;
        closing[slot].pcb = NULL;
        for (struct tcp_pcb *p = tcp_active_pcbs; p; p = p->next)
            if (p == old && !p->callback_arg && p->flags & TF_RXCLOSED) {
                tcp_abort(old);
                break;
            }
    }
    closing[slot].pcb = pcb;
    closing[slot].until = net_now_ms() + CLOSING_MS;
    closing[slot].acked = pcb->lastack;
}

/* drop a connection's PCB and free it; "reset" sends an RST instead of closing in good order */
static void release(conn_t *c, int reset)
{
    struct tcp_pcb *pcb = c->tcp;

    c->tcp = NULL;
    if (c->udp)
        udp_remove(c->udp);
    c->udp = NULL;

    while (c->npending) {
        conn_t *p = &conns[c->pending[0]];
        unqueue(p);
        release(p, 1);
    }

    if (pcb && c->state == LISTENING) {
        tcp_arg(pcb, NULL);
        tcp_close(pcb);
    } else if (pcb) {
        silence(pcb);
        if (reset && pcb->state != CLOSED) {
            tcp_abort(pcb);
        } else {
            /* what was never read is let go, so that lwIP closes in good order and what was sent arrives */
            if (c->type == NS_STREAM && c->fill && c->state == CONNECTED) {
                c->tcp = pcb;
                received(c, c->fill);
                c->tcp = NULL;
            }
            int live = pcb->state != CLOSED && pcb->state != SYN_SENT;
            if (tcp_close(pcb) != ERR_OK) {
                tcp_abort(pcb);
            } else if (live) {
                tcp_setprio(pcb, 0);    /* the first to go if PCBs run out */
                linger(pcb);
            }
        }
    }
    c->used = 0;
}

void net_sock_abort_all(void)
{
    for (int s = 0; s < NET_SOCKETS; s++)
        if (sockets[s] && !sockets[s]->kept) {
            release(sockets[s], 1);
            sockets[s] = NULL;
        }
    for (int i = 0; i < CLOSING; i++)
        if (closing[i].pcb) {
            for (struct tcp_pcb *p = tcp_active_pcbs; p; p = p->next)
                if (p == closing[i].pcb && !p->callback_arg && p->flags & TF_RXCLOSED) {
                    tcp_abort(p);
                    break;
                }
            closing[i].pcb = NULL;
        }
    events = 0;
}

/*
 * After its own FIN, lwIP can move a PCB to TIME-WAIT, and later free it, with no word to us. Only a connection that
 * was shut down for writing and is still open can be in that position.
 */
void net_sock_sweep(void)
{
    for (int i = 0; i < CONNS; i++) {
        conn_t *c = &conns[i];
        if (!c->used || !c->tcp || !c->shut_wr)
            continue;
        struct tcp_pcb *p = tcp_active_pcbs;
        while (p && !(p == c->tcp && p->callback_arg == c))
            p = p->next;
        if (p)
            continue;
        for (p = tcp_tw_pcbs; p; p = p->next)
            if (p == c->tcp && p->callback_arg == c)
                silence(p);
        c->tcp = NULL;
        c->state = DEAD;
        c->eof = 1;
        event(c, NS_EV_CLOSE | NS_EV_READ);
    }
    for (int i = 0; i < CLOSING; i++) {
        if (!closing[i].pcb)
            continue;
        struct tcp_pcb *p = tcp_active_pcbs;
        while (p && !(p == closing[i].pcb && !p->callback_arg && p->flags & TF_RXCLOSED))
            p = p->next;
        if (!p)
            closing[i].pcb = NULL;
    }
}

void net_sock_tick(void)
{
    uint32_t now = net_now_ms();

    for (int i = 0; i < CONNS; i++) {
        conn_t *c = &conns[i];
        if (c->used && c->listener != NONE && now - c->since > PENDING_MS) {
            unqueue(c);
            release(c, 1);
        }
    }
    for (int i = 0; i < CLOSING; i++) {
        struct tcp_pcb *pcb = closing[i].pcb;   /* net_sock_sweep() has just seen that it is still there */
        if (!pcb)
            continue;
        if (pcb->lastack != closing[i].acked) {
            closing[i].acked = pcb->lastack;
            closing[i].until = now + CLOSING_MS;
        } else if ((int32_t)(now - closing[i].until) >= 0) {
            closing[i].pcb = NULL;
            tcp_abort(pcb);
        }
    }
}

int net_sock_count(void)
{
    int n = 0;

    for (int s = 0; s < NET_SOCKETS; s++)
        n += sockets[s] != NULL;
    return n;
}

/* ---- what lwIP calls ------------------------------------------------------------------------------------------- */

static err_t on_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err)
{
    conn_t *c = arg;

    (void)err;
    if (!p) {
        c->eof = 1;
        if (pcb->state == TIME_WAIT) {  /* we closed first: the PCB is lwIP's from here on */
            silence(pcb);
            c->tcp = NULL;
            c->state = DEAD;
        }
        event(c, NS_EV_CLOSE | NS_EV_READ);
        return ERR_OK;
    }
    if (c->shut_rd) {
        tcp_recved(pcb, p->tot_len);
        pbuf_free(p);
        return ERR_OK;
    }
    if (p->tot_len > RING - c->fill)
        return ERR_MEM;                 /* cannot happen within the window; lwIP keeps it if it does */
    ring_put_pbuf(c, p);
    pbuf_free(p);
    event(c, NS_EV_READ);
    return ERR_OK;
}

static err_t on_sent(void *arg, struct tcp_pcb *pcb, u16_t length)
{
    (void)pcb;
    (void)length;
    event(arg, NS_EV_WRITE);
    return ERR_OK;
}

/* the PCB is gone already */
static void on_error(void *arg, err_t err)
{
    conn_t *c = arg;

    c->tcp = NULL;
    if (c->listener != NONE) {          /* nobody has seen this one yet */
        unqueue(c);
        c->used = 0;
        return;
    }
    unsigned what = NS_EV_ERROR;
    if (c->state == CONNECTING) {
        c->err = err == ERR_RST ? NS_ECONNREFUSED : NS_ETIMEDOUT;
        c->state = IDLE;
        what = NS_EV_CONNECT;
    } else {
        if (err == ERR_CLSD) {
            c->eof = 1;
            what = NS_EV_CLOSE;
        } else
            c->err = err == ERR_RST ? NS_ECONNRESET : NS_ECONNABORTED;
        c->state = DEAD;
    }
    event(c, what);
}

static err_t on_connected(void *arg, struct tcp_pcb *pcb, err_t err)
{
    conn_t *c = arg;

    (void)err;
    c->state = CONNECTED;
    c->local_port = pcb->local_port;
    c->local_ip = lwip_ntohl(ip4_addr_get_u32(ip_2_ip4(&pcb->local_ip)));
    event(c, NS_EV_CONNECT | NS_EV_WRITE);
    return ERR_OK;
}

static void set_pcb_options(const conn_t *c, struct tcp_pcb *pcb)
{
    if (c->opts & BIT(NS_OPT_KEEPALIVE))
        ip_set_option(pcb, SOF_KEEPALIVE);
    else
        ip_reset_option(pcb, SOF_KEEPALIVE);
    if (c->opts & BIT(NS_OPT_REUSEADDR))
        ip_set_option(pcb, SOF_REUSEADDR);
    else
        ip_reset_option(pcb, SOF_REUSEADDR);
    if (c->state != LISTENING) {
        if (c->opts & BIT(NS_OPT_NODELAY))
            tcp_nagle_disable(pcb);
        else
            tcp_nagle_enable(pcb);
    }
}

/* a dead caller is noticed after about a quarter of an hour, not two hours */
static void attach(conn_t *c, struct tcp_pcb *pcb)
{
    c->tcp = pcb;
    tcp_arg(pcb, c);
    tcp_recv(pcb, on_recv);
    tcp_sent(pcb, on_sent);
    tcp_err(pcb, on_error);
    pcb->keep_idle = 10 * 60 * 1000;
    pcb->keep_intvl = 30 * 1000;
    pcb->keep_cnt = 8;
}

static err_t on_accept(void *arg, struct tcp_pcb *pcb, err_t err)
{
    conn_t *l = arg, *c;

    if (!pcb || err != ERR_OK || !l)
        return ERR_VAL;
    if (l->npending >= l->backlog || !(c = new_conn(NS_STREAM))) {
        tcp_abort(pcb);
        return ERR_ABRT;
    }
    c->opts = l->opts;
    c->state = CONNECTED;
    c->listener = (int)(l - conns);
    c->since = net_now_ms();
    attach(c, pcb);
    tcp_setprio(pcb, TCP_PRIO_MAX);     /* newcomers never push an established connection out */
    set_pcb_options(c, pcb);
    c->remote_ip = lwip_ntohl(ip4_addr_get_u32(ip_2_ip4(&pcb->remote_ip)));
    c->remote_port = pcb->remote_port;
    c->local_ip = lwip_ntohl(ip4_addr_get_u32(ip_2_ip4(&pcb->local_ip)));
    c->local_port = pcb->local_port;
    l->pending[l->npending++] = (uint8_t)(c - conns);
    event(l, NS_EV_READ);
    return ERR_OK;
}

static void on_datagram(void *arg, struct udp_pcb *pcb, struct pbuf *p, const ip_addr_t *address, u16_t port)
{
    conn_t *c = arg;

    (void)pcb;
    if (!c->shut_rd && p->tot_len + 8u <= RING - c->fill) {
        uint32_t ip = lwip_ntohl(ip4_addr_get_u32(ip_2_ip4(address)));
        uint8_t header[8] = { p->tot_len >> 8, p->tot_len & 255, port >> 8, port & 255,
                              ip >> 24, (ip >> 16) & 255, (ip >> 8) & 255, ip & 255 };
        ring_put(c, header, 8);
        ring_put_pbuf(c, p);
        event(c, NS_EV_READ);
    }
    pbuf_free(p);
}

/* ---- the calls ------------------------------------------------------------------------------------------------- */

static struct tcp_pcb *new_tcp(conn_t *c)
{
    struct tcp_pcb *pcb = tcp_new_ip_type(IPADDR_TYPE_V4);

    if (pcb) {
        attach(c, pcb);
        set_pcb_options(c, pcb);
    }
    return pcb;
}

static int do_socket(int type)
{
    int s = free_socket();
    conn_t *c;

    if (type != NS_STREAM && type != NS_DGRAM)
        return -NS_EINVAL;
    if (s == NONE)
        return -NS_EMFILE;
    if (!(c = new_conn(type)))
        return -NS_ENOBUFS;
    if (type == NS_STREAM) {
        if (!new_tcp(c)) {
            c->used = 0;
            return -NS_ENOBUFS;
        }
    } else {
        if (!(c->udp = udp_new_ip_type(IPADDR_TYPE_V4))) {
            c->used = 0;
            return -NS_ENOBUFS;
        }
        udp_recv(c->udp, on_datagram, c);
    }
    c->sock = s;
    sockets[s] = c;
    return s;
}

static void to_address(ip_addr_t *address, uint32_t ip)
{
    ip_addr_set_ip4_u32(address, lwip_htonl(ip));
}

static int do_bind(conn_t *c, uint32_t ip, uint16_t port)
{
    ip_addr_t address;
    err_t err;

    if (c->state != IDLE || c->local_port)
        return -NS_EINVAL;
    if (ip && !net_is_local(ip))
        return -NS_EADDRNOTAVAIL;
    to_address(&address, ip);
    if (c->type == NS_STREAM) {
        if (!c->tcp && !new_tcp(c))
            return -NS_ENOBUFS;
        err = tcp_bind(c->tcp, &address, port);
    } else {
        err = udp_bind(c->udp, &address, port);
    }
    if (err != ERR_OK)
        return err == ERR_USE ? -NS_EADDRINUSE : -NS_EINVAL;
    c->local_ip = ip;
    c->local_port = c->type == NS_STREAM ? c->tcp->local_port : c->udp->local_port;
    return 0;
}

static int do_listen(conn_t *c, int backlog)
{
    err_t err = ERR_OK;

    if (c->type != NS_STREAM)
        return -NS_EOPNOTSUPP;
    backlog = backlog < 1 ? 1 : backlog > NET_PENDING ? NET_PENDING : backlog;
    if (c->state == LISTENING) {
        c->backlog = (uint8_t)backlog;
        return 0;
    }
    if (c->state != IDLE)
        return -NS_EINVAL;
    if (!c->local_port) {
        int result = do_bind(c, 0, 0);
        if (result)
            return result;
    }
    /* lwIP's own limit is on half-open ones, and net.c keeps those down; ours is on those waiting for accept() */
    struct tcp_pcb *listening = tcp_listen_with_backlog_and_err(c->tcp, 0xff, &err);
    if (!listening)
        return err == ERR_USE ? -NS_EADDRINUSE : -NS_ENOBUFS;
    c->tcp = listening;
    c->state = LISTENING;
    c->backlog = (uint8_t)backlog;
    ((struct tcp_pcb_listen *)listening)->prio = TCP_PRIO_MIN;
    tcp_arg(listening, c);
    tcp_accept(listening, on_accept);
    return 0;
}

static int do_accept(conn_t *l, uint32_t *ip, uint16_t *port)
{
    int s;

    if (l->type != NS_STREAM)
        return -NS_EOPNOTSUPP;
    if (l->state != LISTENING)
        return -NS_EINVAL;
    if (!l->npending)
        return -NS_EWOULDBLOCK;
    if ((s = free_socket()) == NONE)
        return -NS_EMFILE;
    conn_t *c = &conns[l->pending[0]];
    unqueue(c);
    c->sock = s;
    sockets[s] = c;
    c->happened = 0;
    c->kept = l->kept;
    if (ip)
        *ip = c->remote_ip;
    if (port)
        *port = c->remote_port;
    if (l->npending)
        event(l, NS_EV_READ);
    return s;
}

static int do_connect(conn_t *c, uint32_t ip, uint16_t port)
{
    ip_addr_t address;

    to_address(&address, ip);
    if (c->type == NS_DGRAM) {
        if (!ip) {
            udp_disconnect(c->udp);
            c->state = IDLE;
            return 0;
        }
        if (udp_connect(c->udp, &address, port) != ERR_OK)
            return -NS_EADDRINUSE;
        c->state = CONNECTED;
        c->remote_ip = ip;
        c->remote_port = port;
        c->local_port = c->udp->local_port;
        return 0;
    }
    if (c->err) {
        int err = c->err;
        c->err = 0;
        return -err;
    }
    if (c->state == CONNECTING)
        return -NS_EALREADY;
    if (c->state == CONNECTED || c->state == DEAD)
        return -NS_EISCONN;
    if (c->state == LISTENING)
        return -NS_EOPNOTSUPP;
    if (!ip || !port || ip >> 28 >= 14)         /* nowhere, multicast, broadcast */
        return -NS_EADDRNOTAVAIL;
    if (!net_is_local(ip) && !net_lan_up())
        return -NS_ENETDOWN;
    if (!c->tcp) {                              /* a second try after a failed one */
        c->local_port = 0;
        if (!new_tcp(c))
            return -NS_ENOBUFS;
    }
    c->remote_ip = ip;
    c->remote_port = port;
    c->state = CONNECTING;
    err_t err = tcp_connect(c->tcp, &address, port, on_connected);
    if (err != ERR_OK) {
        c->state = IDLE;
        return err == ERR_RTE ? -NS_ENETUNREACH : err == ERR_USE ? -NS_EADDRINUSE : -NS_ENOBUFS;
    }
    c->local_port = c->tcp->local_port;
    return -NS_EINPROGRESS;
}

static int do_send(conn_t *c, const void *data, uint32_t length)
{
    const uint8_t *from = data;
    uint32_t sent = 0;

    if (c->err) {
        int err = c->err;
        c->err = 0;
        return -err;
    }
    if (c->shut_wr || c->state == DEAD)
        return -NS_EPIPE;
    if (c->state != CONNECTED || !c->tcp)
        return -NS_ENOTCONN;
    if (length > 0x7fffffff)
        return -NS_EINVAL;

    while (sent < length && tcp_sndqueuelen(c->tcp) < TCP_SND_QUEUELEN) {
        uint32_t step = length - sent;
        if (step > tcp_sndbuf(c->tcp))
            step = tcp_sndbuf(c->tcp);
        if (step > 0xffff)
            step = 0xffff;
        err_t err = ERR_MEM;
        while (step && (err = tcp_write(c->tcp, from + sent, (u16_t)step,
                                        TCP_WRITE_FLAG_COPY | (sent + step < length ? TCP_WRITE_FLAG_MORE : 0)))
                       == ERR_MEM)
            step = step > TCP_MSS ? step / 2 : 0;
        if (!step || err != ERR_OK)
            break;
        sent += step;
    }
    if (c->tcp)
        tcp_output(c->tcp);
    if (!sent && length)
        return -NS_EWOULDBLOCK;
    return (int)sent;
}

static int do_recv(conn_t *c, void *data, uint32_t length, int flags)
{
    if (c->state == LISTENING)
        return -NS_ENOTCONN;
    if (c->fill) {
        uint32_t n = length < c->fill ? length : c->fill;
        ring_read(c, 0, data, n);
        if (!(flags & NS_PEEK)) {
            ring_drop(c, n);
            received(c, n);
        }
        return (int)n;
    }
    if (c->err) {
        int err = c->err;
        c->err = 0;
        return -err;
    }
    if (c->eof || c->shut_rd || c->state == DEAD)
        return 0;
    if (c->state == IDLE)
        return -NS_ENOTCONN;
    return length ? -NS_EWOULDBLOCK : 0;
}

static int do_sendto(conn_t *c, const void *data, uint32_t length, uint32_t ip, uint16_t port)
{
    ip_addr_t address;

    if (!ip) {
        if (c->state != CONNECTED)
            return -NS_EDESTADDRREQ;
        ip = c->remote_ip;
        port = c->remote_port;
    }
    if (length > UDP_SEND_MAX)
        return -NS_EMSGSIZE;
    if (!port)
        return -NS_EADDRNOTAVAIL;
    if (!net_is_local(ip) && !net_lan_up())
        return -NS_ENETDOWN;
    struct pbuf *p = pbuf_alloc(PBUF_TRANSPORT, (u16_t)length, PBUF_RAM);
    if (!p)
        return -NS_ENOBUFS;
    if (length)
        pbuf_take(p, data, (u16_t)length);
    to_address(&address, ip);
    err_t err = udp_sendto(c->udp, p, &address, port);
    pbuf_free(p);
    c->local_port = c->udp->local_port;
    if (err != ERR_OK)
        return err == ERR_RTE ? -NS_ENETUNREACH : -NS_ENOBUFS;
    return (int)length;
}

static int do_recvfrom(conn_t *c, void *data, uint32_t length, int flags, uint32_t *ip, uint16_t *port)
{
    uint8_t h[8];

    if (!c->fill)
        return c->shut_rd ? 0 : -NS_EWOULDBLOCK;
    ring_read(c, 0, h, 8);
    uint32_t size = (uint32_t)h[0] << 8 | h[1];
    uint32_t n = length < size ? length : size;
    ring_read(c, 8, data, n);
    if (port)
        *port = (uint16_t)(h[2] << 8 | h[3]);
    if (ip)
        *ip = (uint32_t)h[4] << 24 | (uint32_t)h[5] << 16 | (uint32_t)h[6] << 8 | h[7];
    if (!(flags & NS_PEEK))
        ring_drop(c, 8 + size);
    return (int)n;
}

static uint32_t ready(const conn_t *c)
{
    uint32_t r = c->err ? NS_EX | NS_RD | NS_WR : 0;

    if (c->type == NS_DGRAM)
        return r | NS_WR | (c->fill || c->shut_rd ? NS_RD : 0);
    switch (c->state) {
    case LISTENING:
        if (c->npending)
            r |= NS_RD;
        break;
    case CONNECTED:
        if (c->fill || c->eof || c->shut_rd)
            r |= NS_RD;
        if (c->shut_wr || (c->tcp && tcp_sndbuf(c->tcp) >= TCP_MSS && tcp_sndqueuelen(c->tcp) < TCP_SND_QUEUELEN - 4))
            r |= NS_WR;
        break;
    case DEAD:
        r |= NS_RD | NS_WR;
        break;
    default:
        break;
    }
    return r;
}

static int do_shutdown(conn_t *c, int how)
{
    if (how < NS_SHUT_RD || how > NS_SHUT_RDWR)
        return -NS_EINVAL;
    if (c->state != CONNECTED)
        return -NS_ENOTCONN;
    if (how != NS_SHUT_RD && !c->shut_wr && c->type == NS_STREAM && c->tcp) {
        if (tcp_shutdown(c->tcp, 0, 1) != ERR_OK)
            return -NS_ENOBUFS;
    }
    if (how != NS_SHUT_RD)
        c->shut_wr = 1;
    if (how != NS_SHUT_WR && !c->shut_rd) {
        c->shut_rd = 1;
        if (c->type == NS_STREAM)
            received(c, c->fill);
        c->fill = 0;
    }
    event(c, NS_EV_READ | NS_EV_WRITE);
    return 0;
}

/* every call: the lock, and the socket has to be open */
#define CALL(expression) do {                           \
        int result = -NS_EBADF;                        \
        net_port_lock();                                \
        conn_t *c = lookup(s);                          \
        if (c)                                          \
            result = (expression);                      \
        net_port_unlock();                              \
        return result;                                  \
    } while (0)

int ns_socket(int type)
{
    net_port_lock();
    int result = do_socket(type);
    net_port_unlock();
    return result;
}

int ns_close(int s)
{
    int result = -NS_EBADF;

    net_port_lock();
    conn_t *c = lookup(s);
    if (c) {
        release(c, c->opts & BIT(NS_OPT_LINGER0) ? 1 : 0);
        sockets[s] = NULL;
        events &= ~(1u << s);
        result = 0;
    }
    net_port_unlock();
    return result;
}

int ns_keep(int s)
{
    int result = -NS_EBADF;

    net_port_lock();
    conn_t *c = lookup(s);
    if (c) {
        c->kept = 1;
        result = 0;
    }
    net_port_unlock();
    return result;
}

void ns_reset_sockets(void)
{
    net_port_lock();
    net_sock_abort_all();
    net_port_unlock();
}

int ns_bind(int s, uint32_t ip, uint16_t port)         { CALL(do_bind(c, ip, port)); }
int ns_listen(int s, int backlog)                      { CALL(do_listen(c, backlog)); }
int ns_accept(int s, uint32_t *ip, uint16_t *port)     { CALL(do_accept(c, ip, port)); }
int ns_connect(int s, uint32_t ip, uint16_t port)      { CALL(do_connect(c, ip, port)); }

int ns_send(int s, const void *data, uint32_t length)
{
    CALL(c->type == NS_STREAM ? do_send(c, data, length) : do_sendto(c, data, length, 0, 0));
}

int ns_recv(int s, void *data, uint32_t length, int flags)
{
    CALL(c->type == NS_STREAM ? do_recv(c, data, length, flags) : do_recvfrom(c, data, length, flags, NULL, NULL));
}

int ns_sendto(int s, const void *data, uint32_t length, uint32_t ip, uint16_t port)
{
    CALL(c->type == NS_STREAM ? do_send(c, data, length) : do_sendto(c, data, length, ip, port));
}

int ns_recvfrom(int s, void *data, uint32_t length, int flags, uint32_t *ip, uint16_t *port)
{
    int result = -NS_EBADF;

    net_port_lock();
    conn_t *c = lookup(s);
    if (c && c->type == NS_DGRAM) {
        result = do_recvfrom(c, data, length, flags, ip, port);
    } else if (c) {
        result = do_recv(c, data, length, flags);
        if (ip)
            *ip = c->remote_ip;
        if (port)
            *port = c->remote_port;
    }
    net_port_unlock();
    return result;
}

int ns_shutdown(int s, int how)                        { CALL(do_shutdown(c, how)); }

uint32_t ns_ready(int s)
{
    net_port_lock();
    conn_t *c = lookup(s);
    uint32_t result = c ? ready(c) : 0;
    net_port_unlock();
    return result;
}

uint32_t ns_take_events(void)
{
    net_port_lock();
    uint32_t result = events;
    events = 0;
    net_port_unlock();
    return result;
}

uint32_t ns_events(int s)
{
    net_port_lock();
    conn_t *c = lookup(s);
    uint32_t result = c ? c->happened : 0;
    if (c)
        c->happened = 0;
    net_port_unlock();
    return result;
}

int ns_error(int s)
{
    int result = NS_EBADF;

    net_port_lock();
    conn_t *c = lookup(s);
    if (c) {
        result = c->err;
        c->err = 0;
    }
    net_port_unlock();
    return result;
}

static int available(const conn_t *c)
{
    uint8_t h[2];

    if (c->type == NS_STREAM || !c->fill)
        return (int)c->fill;
    ring_read(c, 0, h, 2);
    return h[0] << 8 | h[1];
}

int ns_available(int s)                                { CALL(available(c)); }

static int sockname(const conn_t *c, uint32_t *ip, uint16_t *port)
{
    if (ip)
        *ip = c->local_ip;
    if (port)
        *port = c->local_port;
    return 0;
}

static int peername(const conn_t *c, uint32_t *ip, uint16_t *port)
{
    if (c->state != CONNECTED)
        return -NS_ENOTCONN;
    if (ip)
        *ip = c->remote_ip;
    if (port)
        *port = c->remote_port;
    return 0;
}

int ns_getsockname(int s, uint32_t *ip, uint16_t *port) { CALL(sockname(c, ip, port)); }
int ns_getpeername(int s, uint32_t *ip, uint16_t *port) { CALL(peername(c, ip, port)); }

static int setopt(conn_t *c, int option, int value)
{
    if (option < NS_OPT_NODELAY || option > NS_OPT_LINGER0)
        return -NS_EINVAL;
    if (value)
        c->opts |= BIT(option);
    else
        c->opts &= (uint8_t)~BIT(option);
    /* a listener's options are what accepted connections start with (on_accept) */
    if (c->type == NS_STREAM && c->tcp && c->state != LISTENING) {
        set_pcb_options(c, c->tcp);
        if (option == NS_OPT_NODELAY && value && c->state == CONNECTED)
            tcp_output(c->tcp);
    }
    return 0;
}

int ns_setopt(int s, int option, int value)            { CALL(setopt(c, option, value)); }
int ns_getopt(int s, int option)
{
    CALL(option >= NS_OPT_NODELAY && option <= NS_OPT_LINGER0 ? !!(c->opts & BIT(option)) : -NS_EINVAL);
}
