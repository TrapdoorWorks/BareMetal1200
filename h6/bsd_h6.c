/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * bsdsocket.library on bare metal, with the TCP/IP stack on this side, as in WinUAE. The Amiga sees a 64 KB Zorro II
 * board whose diagnostic area (bsdsocket/bsdsocket.s) makes the library. The library knows nothing about sockets: each
 * function puts its registers in a request block on the caller's stack and writes the block's address to a register of
 * the board. What the function does is here.
 *
 * Nothing here waits. A call that has to block is answered with "wait": the library then Wait()s for the caller's signals
 * and one signal of its own, and makes the same call again. When there is reason to, this file records the signal for
 * that task and raises INT2; the library's interrupt server reads the task and the signals from the board and Signal()s.
 *
 * Every opener of the library has a base and a context of its own (descriptors, errno, signal masks), as in AmiTCP.
 * Sockets themselves are shared, counted by the descriptors and the released entries that hold them.
 *
 * Every address that comes from the Amiga is checked before it is used, and structures in the Amiga's memory are read
 * and written a byte at a time, big end first, so the file also builds on a PC (bsdtest/).
 */

#include <stdint.h>

#include "bsd_h6.h"
#include "net_host.h"
#include "bsdsocket_rom.h"

#ifdef THEA_H6
#include "support.h"
#define say(...)    kprintf(__VA_ARGS__)
#else
#define say(...)    ((void)0)
#endif

#define DIAG_AT         0x0100          /* the diagnostic area in the board: er_InitDiagVec below */
#define REG_REQUEST     0x4000          /* as in bsdsocket.s */
#define REG_EVTASK      0x4010          /* a task with signals waiting for it, or 0 */
#define REG_EVSIGS      0x4014          /* those signals */
#define REG_EVACK       0x4018          /* written with the signals that have been taken */

/* the request block, as in bsdsocket.s */
#define RQ_FUNC         0               /* word: which function */
#define RQ_FLAGS        2               /* word: RETRY */
#define RQ_CTX          4
#define RQ_ARGS         8               /* d0-d3, a0-a3 */
#define RQ_TASK         40
#define RQ_GOT          44              /* signals: pending at the call, or what Wait() gave */
#define RQ_RESULT       48
#define RQ_STATUS       52
#define RQ_WAITMASK     56              /* what to Wait() for besides our own signal */
#define RQ_SETSIGS      60              /* signals to set again */
#define RQ_CLRSIGS      64              /* signals to clear */
#define RQ_SIZE         68

#define RETRY           1u
enum { ST_DONE, ST_WAIT, ST_AGAIN };

enum { D0, D1, D2, D3, A0, A1, A2, A3 };

/* the functions, by place: (-offset - 30) / 6 */
enum {
    F_SOCKET, F_BIND, F_LISTEN, F_ACCEPT, F_CONNECT, F_SENDTO, F_SEND, F_RECVFROM, F_RECV, F_SHUTDOWN, F_SETSOCKOPT,
    F_GETSOCKOPT, F_GETSOCKNAME, F_GETPEERNAME, F_IOCTLSOCKET, F_CLOSESOCKET, F_WAITSELECT, F_SETSOCKETSIGNALS,
    F_GETDTABLESIZE, F_OBTAINSOCKET, F_RELEASESOCKET, F_RELEASECOPYOFSOCKET, F_ERRNO, F_SETERRNOPTR, F_INET_NTOA,
    F_INET_ADDR, F_INET_LNAOF, F_INET_NETOF, F_INET_MAKEADDR, F_INET_NETWORK, F_GETHOSTBYNAME, F_GETHOSTBYADDR,
    F_GETNETBYNAME, F_GETNETBYADDR, F_GETSERVBYNAME, F_GETSERVBYPORT, F_GETPROTOBYNAME, F_GETPROTOBYNUMBER, F_VSYSLOG,
    F_DUP2SOCKET, F_SENDMSG, F_RECVMSG, F_GETHOSTNAME, F_GETHOSTID, F_SOCKETBASETAGLIST, F_GETSOCKETEVENTS,
    F_OPEN = 100, F_CLOSE = 101
};

/* AmigaOS's numbers that the stack does not use */
#define E_INTR              4
#define E_NOTSOCK           38
#define E_PROTOTYPE         41
#define E_SOCKTNOSUPPORT    44
#define E_AFNOSUPPORT       47

#define FIONBIO         0x8004667eu
#define FIONREAD        0x4004667fu
#define FIOASYNC        0x8004667du
#define FIOSETOWN       0x8004667cu
#define FIOGETOWN       0x4004667bu
#define SIOCSPGRP       0x80047308u
#define SIOCGPGRP       0x40047309u
#define SIOCATMARK      0x40047307u

#define SOL_SOCKET      0xffffu
#define SO_DEBUG        0x0001
#define SO_ACCEPTCONN   0x0002
#define SO_REUSEADDR    0x0004
#define SO_KEEPALIVE    0x0008
#define SO_DONTROUTE    0x0010
#define SO_BROADCAST    0x0020
#define SO_USELOOPBACK  0x0040
#define SO_LINGER       0x0080
#define SO_OOBINLINE    0x0100
#define SO_REUSEPORT    0x0200
#define SO_SNDBUF       0x1001
#define SO_RCVBUF       0x1002
#define SO_SNDLOWAT     0x1003
#define SO_RCVLOWAT     0x1004
#define SO_SNDTIMEO     0x1005
#define SO_RCVTIMEO     0x1006
#define SO_ERROR        0x1007
#define SO_TYPE         0x1008
#define SO_EVENTMASK    0x2001

#define MSG_OOB         0x01
#define MSG_PEEK        0x02
#define MSG_WAITALL     0x40
#define MSG_DONTWAIT    0x80

#define FD_ACCEPT_      0x01u           /* libraries/bsdsocket.h's events */
#define FD_CONNECT_     0x02u
#define FD_READ_        0x08u
#define FD_WRITE_       0x10u
#define FD_ERROR_       0x20u
#define FD_CLOSE_       0x40u

#define BREAK_C         0x1000u         /* SIGBREAKF_CTRL_C */

#define CTXS            32              /* openers at once; a bit each in pending_bits */
#define SOCKS           64
#define FDS             64              /* descriptors an opener has; getdtablesize() */
#define RELEASED        32
#define CHUNK           8192            /* most moved in one go, so the chips are not kept waiting */
#define NAME_MOST       256
#define UNIQUE_FIRST    0x10000

/* the library's buffers for each opener, in the Amiga's memory: offsets */
#define B_NTOA          0               /* 16 */
#define B_ERRSTR        16              /* 80 */
#define B_HOSTENT       96              /* 20 */
#define B_HALIASES      116             /* 4 */
#define B_HADDRLIST     120             /* 8 */
#define B_HADDR         128             /* 4 */
#define B_HNAME         132             /* 256 */
#define B_SERVENT       388             /* 16 */
#define B_SALIASES      404             /* 4 */
#define B_SNAME         408             /* 32 */
#define B_SPROTO        440             /* 8 */
#define B_PROTOENT      448             /* 12 */
#define B_PALIASES      460             /* 4 */
#define B_PNAME         464             /* 16 */
#define B_SIZE          480             /* bsdsocket.s gives more */

typedef struct {
    uint8_t used, type, nonblock, async, listening, connecting, connected, oobinline;
    int h;
    int refs;
    int linger;                 /* as NET_OPT_LINGER */
    uint32_t options;           /* the SOL_SOCKET flags that are set */
    uint32_t rcvtimeo, sndtimeo;/* milliseconds, 0 for none */
    uint32_t eventmask, events;
    int owner;                  /* the context told of events, -1 none */
} sock_t;

enum { W_NONE, W_SOCK, W_SELECT, W_NAME };

typedef struct {
    uint8_t used;
    uint16_t generation;
    uint32_t task, wake, area;
    int8_t fd[FDS];             /* a socket's index, or -1 */
    uint32_t error, herror, errno_ptr, errno_size, herrno_ptr;
    uint32_t breakmask, sigio, sigurg, sigevent;
    uint32_t pending;           /* signals the interrupt server has to deliver */
    int events_next;            /* GetSocketEvents starts looking here */
    uint32_t log[4];
    /* the call that is waiting */
    int waiting, wait_sock;
    unsigned wait_mask;
    uint32_t sel_n, sel[3][2];
    int timed;
    uint32_t deadline;
    uint32_t progress;          /* of a send or a recv done in pieces */
} ctx_t;

typedef struct {
    int sock;
    int32_t id;
} released_t;

typedef struct {
    ctx_t *x;
    uint32_t a[8];
    int retry;
    uint32_t got;
    uint32_t result, status, waitmask, setsigs, clrsigs;
} call_t;

static sock_t sock[SOCKS];
static ctx_t ctx[CTXS];
static released_t released[RELEASED];
static int by_handle[NET_HANDLES];          /* socket index + 1 */
static uint32_t pending_bits;               /* contexts with signals to deliver */
static int event_ctx = -1;                  /* the one the interrupt server is being told of */
static int32_t unique_id = UNIQUE_FIRST;
static int dirty, waiters;
static uint32_t looked;                     /* when every waiter was last looked at */

static int present;
static int network_allowed = 1;             /* h6_bsd_allow_network(): off only when a configuration says so */
static uint32_t base;
static uintptr_t memory_zero;
static uint32_t memory_top = 0xa00000, memory_vram, memory_vram_size;

/* ---- the Amiga's memory ---------------------------------------------------------------------------------------- */

void h6_bsd_memory(uintptr_t zero, uint32_t top, uint32_t vram, uint32_t vram_size)
{
    memory_zero = zero;
    memory_top = top;
    memory_vram = vram;
    memory_vram_size = vram_size;
}

static uintptr_t fast32;
static uint32_t fast32_at, fast32_size;

void h6_bsd_fast32(uintptr_t memory, uint32_t address, uint32_t length)
{
    fast32 = memory;
    fast32_at = address;
    fast32_size = length;
}

/* length bytes at an Amiga address for writing, or 0 if they are not all in its memory above the vectors */
static uint8_t *guest(uint32_t address, uint32_t length)
{
    static uint8_t nothing[1];

    if (!length)
        return nothing;
    if (address >= fast32_at && address - fast32_at < fast32_size)
        return length <= fast32_size - (address - fast32_at) ? (uint8_t *)(fast32 + (address - fast32_at)) : 0;
    if (address >= 0x400 && address < memory_top && length <= memory_top - address)
        return (uint8_t *)(memory_zero + address);
    if (memory_vram_size && address >= memory_vram && address - memory_vram < memory_vram_size &&
        length <= memory_vram_size - (address - memory_vram))
        return (uint8_t *)(memory_zero + address);
    return 0;
}

static int extrom;

void h6_bsd_extrom(int there)
{
    extrom = there;
}

/* and for reading, which may also be from the ROM, or the extended one */
static const uint8_t *guest_in(uint32_t address, uint32_t length)
{
    if (length && address >= 0xf80000 && address < 0x1000000 && length <= 0x1000000 - address)
        return (const uint8_t *)(memory_zero + address);
    if (length && extrom && ((address & ~0x7ffffu) == 0xe00000 || (address & ~0x7ffffu) == 0xf00000) &&
        length <= 0x80000 - (address & 0x7ffff))
        return (const uint8_t *)(memory_zero + address);
    return guest(address, length);
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static uint32_t get16(const uint8_t *p)
{
    return (uint32_t)p[0] << 8 | p[1];
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static void put16(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

/* a long at an address; 0, or -1 if it is not there */
static int peek32(uint32_t address, uint32_t *v)
{
    const uint8_t *p = guest_in(address, 4);
    if (!p)
        return -1;
    *v = get32(p);
    return 0;
}

static int poke32(uint32_t address, uint32_t v)
{
    uint8_t *p = guest(address, 4);
    if (!p)
        return -1;
    put32(p, v);
    return 0;
}

static void zero(void *p, uint32_t n)
{
    uint8_t *b = p;
    while (n--)
        *b++ = 0;
}

/* a C string from the Amiga: 1, or 0 if it is not in memory or does not fit */
static int string(uint32_t address, char *out, uint32_t size)
{
    for (uint32_t i = 0; i < size; i++) {
        const uint8_t *p = guest_in(address + i, 1);
        if (!p)
            return 0;
        if (!(out[i] = (char)*p))
            return 1;
    }
    return 0;
}

static void put_string(uint8_t *to, const char *s, uint32_t size)
{
    uint32_t i = 0;
    for (; s[i] && i < size - 1; i++)
        to[i] = (uint8_t)s[i];
    to[i] = 0;
}

static int same_word(const char *a, const char *b)
{
    for (;; a++, b++) {
        char x = *a >= 'A' && *a <= 'Z' ? *a + 32 : *a;
        char y = *b >= 'A' && *b <= 'Z' ? *b + 32 : *b;
        if (x != y)
            return 0;
        if (!x)
            return 1;
    }
}

/* ---- errors and signals ---------------------------------------------------------------------------------------- */

static void store_errno(ctx_t *x, uint32_t e)
{
    x->error = e;
    if (x->errno_ptr) {
        uint8_t *p = guest(x->errno_ptr, x->errno_size);
        if (p && x->errno_size == 4)
            put32(p, e);
        else if (p && x->errno_size == 2)
            put16(p, e);
        else if (p && x->errno_size == 1)
            p[0] = (uint8_t)e;
    }
}

static void store_herrno(ctx_t *x, uint32_t e)
{
    x->herror = e;
    if (x->herrno_ptr)
        poke32(x->herrno_ptr, e);
}

static void fail(call_t *c, int e)
{
    store_errno(c->x, (uint32_t)e);
    c->result = 0xffffffffu;
}

static void post(ctx_t *x, uint32_t signals)
{
    if (signals && x->used) {
        x->pending |= signals;
        pending_bits |= 1u << (x - ctx);
    }
}

static void sock_event(sock_t *s, uint32_t events)
{
    if (s->owner < 0)
        return;
    ctx_t *x = &ctx[s->owner];
    events &= s->eventmask;
    if (events) {
        s->events |= events;
        post(x, x->sigevent);
    }
    if (s->async)
        post(x, x->sigio);
}

/* what is already so, for an event mask that has only now been set or a socket only now taken */
static void sock_current(sock_t *s)
{
    unsigned ready = s->eventmask ? net_ready(s->h) : 0;
    uint32_t e = 0;

    if (ready & NET_READABLE)
        e |= s->listening ? FD_ACCEPT_ : FD_READ_;
    if ((ready & NET_WRITABLE) && s->connected)
        e |= FD_WRITE_;
    if (e) {
        uint32_t async = s->async;
        s->async = 0;
        sock_event(s, e);
        s->async = (uint8_t)async;
    }
}

void h6_bsd_event(int h, unsigned events)
{
    dirty = 1;
    if (h < 0 || h >= NET_HANDLES || !by_handle[h])
        return;
    sock_t *s = &sock[by_handle[h] - 1];
    uint32_t e = 0;

    if (events & NET_EV_READ)
        e |= s->listening ? FD_ACCEPT_ : FD_READ_;
    if (events & NET_EV_WRITE)
        e |= FD_WRITE_;
    if (events & NET_EV_CONNECT)
        e |= FD_CONNECT_;
    if (events & NET_EV_CLOSE)
        e |= FD_CLOSE_;
    if (events & NET_EV_ERROR)
        e |= FD_ERROR_;
    sock_event(s, e);
}

void h6_bsd_resolved(void)
{
    dirty = 1;
}

/* ---- sockets and descriptors ----------------------------------------------------------------------------------- */

static int sock_new(int h, int type)
{
    for (int i = 0; i < SOCKS; i++)
        if (!sock[i].used) {
            sock_t *s = &sock[i];
            zero(s, sizeof *s);
            s->used = 1;
            s->type = (uint8_t)type;
            s->h = h;
            s->linger = -1;
            s->owner = -1;
            s->refs = 1;
            if (h >= 0 && h < NET_HANDLES)
                by_handle[h] = i + 1;
            return i;
        }
    return -1;
}

static void sock_drop(int i)
{
    sock_t *s = &sock[i];
    if (!s->used || --s->refs > 0)
        return;
    if (s->h >= 0 && s->h < NET_HANDLES)
        by_handle[s->h] = 0;
    net_close(s->h);
    s->used = 0;
    dirty = 1;
}

static int fd_free(const ctx_t *x)
{
    for (int i = 0; i < FDS; i++)
        if (x->fd[i] < 0)
            return i;
    return -1;
}

/* the socket behind a descriptor; 0, with errno set, if there is none */
static sock_t *sock_of(call_t *c, uint32_t fd)
{
    if (fd < FDS && c->x->fd[fd] >= 0)
        return &sock[c->x->fd[fd]];
    fail(c, NET_EBADF);
    return 0;
}

static void fd_close(ctx_t *x, int fd)
{
    int i = x->fd[fd];
    if (i < 0)
        return;
    x->fd[fd] = -1;
    if (sock[i].owner == (int)(x - ctx)) {
        /* told no longer, unless this context has it under another number */
        int still = 0;
        for (int j = 0; j < FDS; j++)
            still |= x->fd[j] == i;
        if (!still) {
            sock[i].owner = -1;
            sock[i].events = 0;
        }
    }
    sock_drop(i);
}

/* ---- waiting ---------------------------------------------------------------------------------------------------- */

static int expired(const ctx_t *x)
{
    return x->timed && (int32_t)(net_time_ms() - x->deadline) >= 0;
}

static void start_timer(ctx_t *x, uint32_t ms)
{
    x->timed = 1;
    x->deadline = net_time_ms() + ms;
}

static void wait_for(call_t *c, int kind, uint32_t also)
{
    c->x->waiting = kind;
    c->status = ST_WAIT;
    c->waitmask = c->x->breakmask | also;
}

/* 1 if a break signal ends this call, which then has to set its result */
static int broken(call_t *c)
{
    uint32_t b = c->got & c->x->breakmask;
    if (!c->retry || !b)
        return 0;
    c->setsigs = b;
    return 1;
}

/*
 * The socket is not ready: fail, or wait for what mask says. done is what has been moved already, which is the result
 * if the call has to end here. timeout: milliseconds, 0 for none.
 */
static void block_sock(call_t *c, sock_t *s, unsigned mask, int dontwait, uint32_t done, uint32_t timeout)
{
    int e = 0;

    if (s->nonblock || dontwait)
        e = NET_EWOULDBLOCK;
    else if (broken(c))
        e = E_INTR;
    else if (c->x->timed && expired(c->x))
        e = NET_EWOULDBLOCK;
    if (e) {
        if (done)
            c->result = done;
        else
            fail(c, e);
        return;
    }
    if (timeout && !c->x->timed)
        start_timer(c->x, timeout);
    c->x->wait_sock = (int)(s - sock);
    c->x->wait_mask = mask;
    wait_for(c, W_SOCK, 0);
}

/* how many of the set's descriptors are ready; with out, which */
static int select_ready(const ctx_t *x, uint32_t out[3][2])
{
    static const unsigned want[3] = { NET_READABLE, NET_WRITABLE, NET_EXCEPT };
    int n = 0;

    for (uint32_t fd = 0; fd < x->sel_n; fd++) {
        uint32_t w = fd / 32, bit = 1u << (fd % 32);
        if (!((x->sel[0][w] | x->sel[1][w] | x->sel[2][w]) & bit) || x->fd[fd] < 0)
            continue;
        unsigned ready = net_ready(sock[x->fd[fd]].h);
        for (int k = 0; k < 3; k++)
            if ((x->sel[k][w] & bit) && (ready & want[k])) {
                n++;
                if (out)
                    out[k][w] |= bit;
            }
    }
    return n;
}

static void do_waitselect(call_t *c)
{
    ctx_t *x = c->x;
    uint32_t n = c->a[D0], sets[3] = { c->a[A0], c->a[A1], c->a[A2] }, timeout = c->a[A3], sigptr = c->a[D1];
    uint32_t wanted = 0, out[3][2] = { { 0 } };
    int zero_time = 0;

    if ((int32_t)n < 0) {
        fail(c, NET_EINVAL);
        return;
    }
    if (n > FDS)
        n = FDS;
    if (sigptr && peek32(sigptr, &wanted)) {
        fail(c, NET_EINVAL);
        return;
    }
    x->sel_n = n;
    for (int k = 0; k < 3; k++)
        for (uint32_t w = 0; w < 2; w++) {
            uint32_t v = 0;
            if (sets[k] && w * 32 < n) {
                if (peek32(sets[k] + 4 * w, &v)) {
                    fail(c, NET_EINVAL);
                    return;
                }
                if (n - w * 32 < 32)
                    v &= (1u << (n - w * 32)) - 1;
            }
            x->sel[k][w] = v;
        }
    for (uint32_t fd = 0; fd < n; fd++)
        if ((x->sel[0][fd / 32] | x->sel[1][fd / 32] | x->sel[2][fd / 32]) & 1u << (fd % 32) && x->fd[fd] < 0) {
            fail(c, NET_EBADF);
            return;
        }
    if (timeout) {
        uint32_t sec, micro;
        if (peek32(timeout, &sec) || peek32(timeout + 4, &micro) || (int32_t)sec < 0 || micro >= 1000000) {
            fail(c, NET_EINVAL);
            return;
        }
        if (sec > 2000000)
            sec = 2000000;
        uint32_t ms = sec * 1000 + (micro + 999) / 1000;
        zero_time = !ms;
        if (ms && !c->retry)
            start_timer(x, ms);
    }

    uint32_t signals = c->got & wanted;
    int ready = select_ready(x, out);
    if (!ready && !signals && !zero_time && !expired(x)) {
        if (broken(c)) {
            if (sigptr)
                poke32(sigptr, 0);
            fail(c, E_INTR);
            return;
        }
        wait_for(c, W_SELECT, wanted);
        return;
    }

    for (int k = 0; k < 3; k++)
        for (uint32_t w = 0; w * 32 < n; w++)
            if (sets[k] && poke32(sets[k] + 4 * w, out[k][w])) {
                fail(c, NET_EINVAL);
                return;
            }
    if (sigptr)
        poke32(sigptr, signals);
    if (c->retry)
        c->setsigs = c->got & x->breakmask & ~wanted;   /* Wait() took it: give it back */
    else
        c->clrsigs = signals;                           /* reported, so no longer pending */
    c->result = (uint32_t)ready;
}

static int satisfied(const ctx_t *x)
{
    if (expired(x))
        return 1;
    switch (x->waiting) {
    case W_SOCK: {
        const sock_t *s = &sock[x->wait_sock];
        return !s->used || (net_ready(s->h) & x->wait_mask) != 0;
    }
    case W_SELECT:
        return select_ready(x, 0) != 0;
    default:
        return 0;
    }
}

void h6_bsd_poll(void)
{
    net_poll();
    if (!waiters)
        return;
    uint32_t now = net_time_ms();
    /* all of them now and then, in case a stack reports too little */
    int all = dirty || now - looked >= 100;
    if (all) {
        dirty = 0;
        looked = now;
    }
    waiters = 0;
    for (int i = 0; i < CTXS; i++) {
        ctx_t *x = &ctx[i];
        if (!x->used || !x->waiting)
            continue;
        if ((all && (x->waiting == W_NAME || satisfied(x))) || expired(x)) {
            x->waiting = W_NONE;
            post(x, x->wake);
        } else {
            waiters++;
        }
    }
}

int h6_bsd_irq(void)
{
    return pending_bits != 0;
}

/* ---- the calls on sockets --------------------------------------------------------------------------------------- */

/* a struct sockaddr_in from the Amiga: 0, or -1 with errno set */
static int get_address(call_t *c, uint32_t at, uint32_t length, net_addr_t *a)
{
    const uint8_t *p = length >= 8 ? guest_in(at, 8) : 0;
    if (!p) {
        fail(c, NET_EINVAL);
        return -1;
    }
    if (p[1] != 2 && p[1] != 0) {
        fail(c, E_AFNOSUPPORT);
        return -1;
    }
    a->port = (uint16_t)get16(p + 2);
    a->addr = get32(p + 4);
    return 0;
}

static void put_address(uint32_t at, uint32_t length_at, const net_addr_t *a)
{
    uint8_t s[16];
    uint32_t room;

    if (!at || !length_at || peek32(length_at, &room) || (int32_t)room < 0)
        return;
    zero(s, sizeof s);
    s[0] = 16;
    s[1] = 2;
    put16(s + 2, a->port);
    put32(s + 4, a->addr);
    if (room > 16)
        room = 16;
    uint8_t *p = guest(at, room);
    if (!p)
        return;
    for (uint32_t i = 0; i < room; i++)
        p[i] = s[i];
    poke32(length_at, 16);
}

static void do_socket(call_t *c)
{
    uint32_t domain = c->a[D0], type = c->a[D1], protocol = c->a[D2];
    int kind, fd = fd_free(c->x);

    if (domain != 2) {
        fail(c, E_AFNOSUPPORT);
        return;
    }
    if (type == 1 && (protocol == 0 || protocol == 6))
        kind = NET_TCP;
    else if (type == 2 && (protocol == 0 || protocol == 17))
        kind = NET_UDP;
    else if (type == 3 && protocol == 1)
        kind = NET_RAW_ICMP;
    else {
        fail(c, type == 1 || type == 2 ? E_PROTOTYPE : type == 3 ? NET_EPROTONOSUPPORT : E_SOCKTNOSUPPORT);
        return;
    }
    if (fd < 0) {
        fail(c, NET_EMFILE);
        return;
    }
    int h = net_socket(kind);
    if (h < 0) {
        fail(c, -h);
        return;
    }
    int i = sock_new(h, kind);
    if (i < 0) {
        net_close(h);
        fail(c, NET_ENOBUFS);
        return;
    }
    sock[i].owner = (int)(c->x - ctx);
    c->x->fd[fd] = (int8_t)i;
    c->result = (uint32_t)fd;
}

static void do_accept(call_t *c, sock_t *s)
{
    int fd = fd_free(c->x), slot;
    net_addr_t peer = { 0, 0 };

    if (s->type != NET_TCP) {
        fail(c, NET_EOPNOTSUPP);
        return;
    }
    if (!s->listening) {
        fail(c, NET_EINVAL);
        return;
    }
    if (fd < 0) {
        fail(c, NET_EMFILE);
        return;
    }
    for (slot = 0; slot < SOCKS && sock[slot].used; slot++)
        ;
    if (slot == SOCKS) {
        fail(c, NET_ENOBUFS);
        return;
    }
    int h = net_accept(s->h, &peer);
    if (h == -NET_EWOULDBLOCK) {
        block_sock(c, s, NET_READABLE, 0, 0, s->rcvtimeo);
        return;
    }
    if (h < 0) {
        fail(c, -h);
        return;
    }
    int i = sock_new(h, NET_TCP);
    sock_t *n = &sock[i];
    n->connected = 1;
    n->nonblock = s->nonblock;
    n->async = s->async;
    n->oobinline = s->oobinline;
    n->linger = s->linger;
    n->options = s->options & ~(uint32_t)SO_ACCEPTCONN;
    n->rcvtimeo = s->rcvtimeo;
    n->sndtimeo = s->sndtimeo;
    n->eventmask = s->eventmask;
    n->owner = (int)(c->x - ctx);
    c->x->fd[fd] = (int8_t)i;
    put_address(c->a[A0], c->a[A1], &peer);
    sock_current(n);
    c->result = (uint32_t)fd;
}

static void do_connect(call_t *c, sock_t *s)
{
    net_addr_t a;

    if (s->listening) {
        fail(c, NET_EOPNOTSUPP);
        return;
    }
    if (s->connecting) {
        if (net_ready(s->h) & NET_WRITABLE) {
            int e = net_error(s->h);
            s->connecting = 0;
            s->connected = !e;
            if (e)
                fail(c, e);
            else if (c->retry)
                c->result = 0;
            else
                fail(c, NET_EISCONN);
        } else if (!c->retry) {
            fail(c, NET_EALREADY);
        } else if (broken(c)) {
            fail(c, E_INTR);                    /* the connecting goes on */
        } else {
            block_sock(c, s, NET_WRITABLE, 0, 0, 0);
        }
        return;
    }
    if (c->retry) {                             /* finished while we were asleep, by another hand */
        c->result = s->connected ? 0 : 0xffffffffu;
        if (!s->connected)
            fail(c, NET_ECONNABORTED);
        return;
    }
    if (s->connected && s->type == NET_TCP) {
        fail(c, NET_EISCONN);
        return;
    }
    if (get_address(c, c->a[A0], c->a[D1], &a))
        return;
    int e = net_connect(s->h, &a);
    if (!e) {
        s->connected = 1;
        c->result = 0;
    } else if (e == -NET_EINPROGRESS) {
        s->connecting = 1;
        if (s->nonblock)
            fail(c, NET_EINPROGRESS);
        else
            block_sock(c, s, NET_WRITABLE, 0, 0, 0);
    } else {
        fail(c, -e);
    }
}

static void do_send(call_t *c, sock_t *s, int to_given)
{
    uint32_t at = c->a[A0], length = c->a[D1], flags = c->a[D2];
    net_addr_t to;

    if ((int32_t)length < 0) {
        fail(c, NET_EINVAL);
        return;
    }
    const uint8_t *p = guest_in(at, length);
    if (!p) {
        fail(c, NET_EINVAL);
        return;
    }
    if (to_given && c->a[A1]) {
        if (get_address(c, c->a[A1], c->a[D3], &to))
            return;
    } else {
        to_given = 0;
    }
    if (s->type != NET_TCP && length > 65507) {
        fail(c, NET_EMSGSIZE);
        return;
    }
    uint32_t done = c->x->progress;
    if (done > length)
        done = length;
    uint32_t most = length - done;
    if (s->type == NET_TCP && most > CHUNK)
        most = CHUNK;
    int32_t n = net_send(s->h, p + done, most, to_given && s->type != NET_TCP ? &to : 0);
    if (n >= 0) {
        done += (uint32_t)n;
        c->x->progress = done;
        if (done >= length || s->type != NET_TCP)
            c->result = done;
        else if ((uint32_t)n == most)
            c->status = ST_AGAIN;
        else
            block_sock(c, s, NET_WRITABLE, flags & MSG_DONTWAIT, done, s->sndtimeo);
    } else if (n == -NET_EWOULDBLOCK) {
        block_sock(c, s, NET_WRITABLE, flags & MSG_DONTWAIT, done, s->sndtimeo);
    } else if (done) {
        c->result = done;
    } else {
        fail(c, -n);
    }
}

static void do_recv(call_t *c, sock_t *s, int from_wanted)
{
    uint32_t at = c->a[A0], length = c->a[D1], flags = c->a[D2];
    net_addr_t from = { 0, 0 };

    if ((int32_t)length < 0) {
        fail(c, NET_EINVAL);
        return;
    }
    uint8_t *p = guest(at, length);
    if (!p) {
        fail(c, NET_EINVAL);
        return;
    }
    if (flags & MSG_OOB) {                      /* there is never any urgent data */
        fail(c, NET_EINVAL);
        return;
    }
    if (s->listening) {
        fail(c, NET_ENOTCONN);
        return;
    }
    uint32_t done = c->x->progress;
    if (done > length)
        done = length;
    uint32_t most = length - done;
    if (s->type == NET_TCP && most > CHUNK)
        most = CHUNK;
    int all = (flags & MSG_WAITALL) && !(flags & (MSG_PEEK | MSG_DONTWAIT)) && s->type == NET_TCP && !s->nonblock;
    int32_t n = net_recv(s->h, p + done, most, flags & MSG_PEEK ? NET_PEEK : 0, &from);
    if (n >= 0) {
        done += (uint32_t)n;
        c->x->progress = done;
        if (from_wanted) {
            if (s->type == NET_TCP)
                net_name(s->h, 1, &from);
            put_address(c->a[A1], c->a[A2], &from);
        }
        if (all && n && done < length) {
            if (net_ready(s->h) & NET_READABLE)
                c->status = ST_AGAIN;
            else
                block_sock(c, s, NET_READABLE, 0, done, s->rcvtimeo);
        } else {
            c->result = done;
        }
    } else if (n == -NET_EWOULDBLOCK) {
        block_sock(c, s, NET_READABLE, flags & MSG_DONTWAIT, done, s->rcvtimeo);
    } else if (done) {
        c->result = done;
    } else {
        fail(c, -n);
    }
}

/* a number of 1, 2 or 4 bytes */
static int option_value(uint32_t at, uint32_t length, int32_t *v)
{
    uint32_t n = length >= 4 ? 4 : length;
    const uint8_t *p = n && n != 3 ? guest_in(at, n) : 0;
    if (!p)
        return -1;
    *v = n == 4 ? (int32_t)get32(p) : n == 2 ? (int32_t)get16(p) : p[0];
    return 0;
}

static int host_option(uint32_t level, uint32_t name)
{
    if (level == SOL_SOCKET) {
        switch (name) {
        case SO_REUSEADDR: case SO_REUSEPORT: return NET_OPT_REUSEADDR;
        case SO_KEEPALIVE: return NET_OPT_KEEPALIVE;
        case SO_BROADCAST: return NET_OPT_BROADCAST;
        case SO_SNDBUF: return NET_OPT_SNDBUF;
        case SO_RCVBUF: return NET_OPT_RCVBUF;
        }
    } else if (level == 6) {                    /* IPPROTO_TCP */
        return name == 1 ? NET_OPT_NODELAY : name == 2 ? NET_OPT_MAXSEG : 0;
    } else if (level == 0) {                    /* IPPROTO_IP */
        return name == 3 ? NET_OPT_TOS : name == 4 ? NET_OPT_TTL : 0;
    }
    return 0;
}

static void do_setsockopt(call_t *c, sock_t *s)
{
    uint32_t level = c->a[D1], name = c->a[D2], at = c->a[A0], length = c->a[D3];
    int32_t v = 0;

    if (option_value(at, length, &v)) {
        fail(c, NET_EINVAL);
        return;
    }
    c->result = 0;
    if (level == SOL_SOCKET) {
        switch (name) {
        case SO_LINGER: {
            uint32_t on, seconds;
            if (length < 8 || peek32(at, &on) || peek32(at + 4, &seconds)) {
                fail(c, NET_EINVAL);
                return;
            }
            s->linger = on ? (int)(seconds > 3600 ? 3600 : seconds) : -1;
            net_setopt(s->h, NET_OPT_LINGER, s->linger);
            return;
        }
        case SO_RCVTIMEO: case SO_SNDTIMEO: {
            uint32_t sec, micro;
            if (length < 8 || peek32(at, &sec) || peek32(at + 4, &micro) || micro >= 1000000) {
                fail(c, NET_EINVAL);
                return;
            }
            uint32_t ms = (sec > 2000000 ? 2000000 : sec) * 1000 + (micro + 999) / 1000;
            if (name == SO_RCVTIMEO)
                s->rcvtimeo = ms;
            else
                s->sndtimeo = ms;
            return;
        }
        case SO_EVENTMASK:
            s->eventmask = (uint32_t)v;
            s->events &= s->eventmask;
            s->owner = (int)(c->x - ctx);
            sock_current(s);
            return;
        case SO_OOBINLINE:
            s->oobinline = v != 0;
            /* fall through */
        case SO_DEBUG: case SO_REUSEADDR: case SO_REUSEPORT: case SO_KEEPALIVE: case SO_DONTROUTE: case SO_BROADCAST:
        case SO_USELOOPBACK:
            s->options = v ? s->options | name : s->options & ~name;
            break;
        case SO_SNDBUF: case SO_RCVBUF:
            break;
        case SO_SNDLOWAT: case SO_RCVLOWAT:
            return;
        default:
            fail(c, NET_ENOPROTOOPT);
            return;
        }
    }
    int option = host_option(level, name);
    if (option)
        net_setopt(s->h, option, v);            /* a stack that does not keep it: no harm */
    else if (level != SOL_SOCKET)
        fail(c, NET_ENOPROTOOPT);
}

static void do_getsockopt(call_t *c, sock_t *s)
{
    uint32_t level = c->a[D1], name = c->a[D2], at = c->a[A0], length_at = c->a[A1], room;
    uint32_t v[2] = { 0, 0 }, size = 4;

    if (peek32(length_at, &room) || (int32_t)room < 0) {
        fail(c, NET_EINVAL);
        return;
    }
    int option = host_option(level, name), kept = 0;
    if (level == SOL_SOCKET && name == SO_ERROR) {
        v[0] = (uint32_t)net_error(s->h);
        if (s->connecting && (net_ready(s->h) & NET_WRITABLE)) {
            s->connecting = 0;
            s->connected = !v[0];
        }
    } else if (level == SOL_SOCKET && name == SO_TYPE) {
        v[0] = s->type == NET_TCP ? 1 : s->type == NET_UDP ? 2 : 3;
    } else if (level == SOL_SOCKET && name == SO_LINGER) {
        v[0] = s->linger >= 0;
        v[1] = s->linger >= 0 ? (uint32_t)s->linger : 0;
        size = 8;
    } else if (level == SOL_SOCKET && (name == SO_RCVTIMEO || name == SO_SNDTIMEO)) {
        uint32_t ms = name == SO_RCVTIMEO ? s->rcvtimeo : s->sndtimeo;
        v[0] = ms / 1000;
        v[1] = ms % 1000 * 1000;
        size = 8;
    } else if (level == SOL_SOCKET && name == SO_EVENTMASK) {
        v[0] = s->eventmask;
    } else if (level == SOL_SOCKET && name == SO_ACCEPTCONN) {
        v[0] = s->listening;
    } else {
        int value = 0;
        if (option && !net_getopt(s->h, option, &value))
            v[0] = (uint32_t)value, kept = 1;
        if (!kept && level == SOL_SOCKET && name < 0x1000 && name && !(name & (name - 1)))
            v[0] = s->options & name, kept = 1;
        if (!kept) {
            fail(c, NET_ENOPROTOOPT);
            return;
        }
    }
    if (room > size)
        room = size;
    uint8_t *p = guest(at, room), bytes[8];
    if (!p) {
        fail(c, NET_EINVAL);
        return;
    }
    put32(bytes, v[0]);
    put32(bytes + 4, v[1]);
    for (uint32_t i = 0; i < room; i++)
        p[i] = bytes[i];
    poke32(length_at, room);
    c->result = 0;
}

static void do_ioctl(call_t *c, sock_t *s)
{
    uint32_t request = c->a[D1], at = c->a[A0], v = 0;

    c->result = 0;
    switch (request) {
    case FIONBIO: case FIOASYNC: case FIOSETOWN: case SIOCSPGRP:
        if (peek32(at, &v)) {
            fail(c, NET_EINVAL);
        } else if (request == FIONBIO) {
            s->nonblock = v != 0;
        } else if (request == FIOASYNC) {
            s->async = v != 0;
            s->owner = (int)(c->x - ctx);
        }
        break;
    case FIONREAD:
        if (poke32(at, net_available(s->h)))
            fail(c, NET_EINVAL);
        break;
    case SIOCATMARK: case FIOGETOWN: case SIOCGPGRP:
        if (poke32(at, 0))
            fail(c, NET_EINVAL);
        break;
    default:
        fail(c, NET_EOPNOTSUPP);
    }
}

static void do_release(call_t *c, int copy)
{
    int32_t id = (int32_t)c->a[D1];
    sock_t *s = sock_of(c, c->a[D0]);
    int r;

    if (!s)
        return;
    if (id != -1 && (id < 0 || id > 0xffff)) {
        fail(c, NET_EINVAL);
        return;
    }
    for (r = 0; r < RELEASED && released[r].sock >= 0; r++)
        ;
    if (r == RELEASED) {
        fail(c, NET_EMFILE);
        return;
    }
    if (id == -1) {
        if (unique_id < UNIQUE_FIRST)
            unique_id = UNIQUE_FIRST;
        id = unique_id;
        unique_id = unique_id == 0x7fffffff ? UNIQUE_FIRST : unique_id + 1;
    }
    released[r].sock = (int)(s - sock);
    released[r].id = id;
    s->refs++;
    if (!copy)
        fd_close(c->x, (int)c->a[D0]);
    c->result = (uint32_t)id;
}

static void do_obtain(call_t *c)
{
    int32_t id = (int32_t)c->a[D0];
    uint32_t domain = c->a[D1], type = c->a[D2];
    int fd = fd_free(c->x);

    for (int r = 0; r < RELEASED; r++) {
        if (released[r].sock < 0 || released[r].id != id)
            continue;
        sock_t *s = &sock[released[r].sock];
        uint32_t its = s->type == NET_TCP ? 1 : s->type == NET_UDP ? 2 : 3;
        if ((domain && domain != 2) || (type && type != its))
            continue;
        if (fd < 0) {
            fail(c, NET_EMFILE);
            return;
        }
        c->x->fd[fd] = (int8_t)released[r].sock;
        released[r].sock = -1;              /* its hold is the descriptor's now */
        s->owner = (int)(c->x - ctx);
        s->events = 0;
        sock_current(s);
        c->result = (uint32_t)fd;
        return;
    }
    fail(c, NET_EINVAL);
}

static void do_dup2(call_t *c)
{
    int32_t to = (int32_t)c->a[D1];
    sock_t *s = sock_of(c, c->a[D0]);

    if (!s)
        return;
    if (to == -1)
        to = fd_free(c->x);
    if (to < 0 || to >= FDS) {
        fail(c, to == -1 ? NET_EMFILE : NET_EBADF);
        return;
    }
    if ((uint32_t)to != c->a[D0]) {
        s->refs++;
        fd_close(c->x, to);
        c->x->fd[to] = (int8_t)(s - sock);
    }
    c->result = (uint32_t)to;
}

static void do_getevents(call_t *c)
{
    ctx_t *x = c->x;

    for (int k = 0; k < FDS; k++) {
        int fd = (x->events_next + k) % FDS;
        if (x->fd[fd] < 0 || !sock[x->fd[fd]].events || sock[x->fd[fd]].owner != (int)(x - ctx))
            continue;
        if (poke32(c->a[A0], sock[x->fd[fd]].events))
            break;
        sock[x->fd[fd]].events = 0;
        x->events_next = fd + 1;
        c->result = (uint32_t)fd;
        return;
    }
    c->result = 0xffffffffu;
}

/* ---- names and addresses ---------------------------------------------------------------------------------------- */

/* dotted numbers as BSD reads them: one to four parts, decimal, octal or hex; 0 if it is not one */
static int parse_address(const char *s, uint32_t *out, int network)
{
    uint32_t part[4];
    int n = 0;

    for (;;) {
        uint32_t v = 0, radix = 10, digits = 0;
        if (*s == '0') {
            radix = 8;
            s++;
            digits = 1;
            if (*s == 'x' || *s == 'X') {
                radix = 16;
                s++;
                digits = 0;
            }
        }
        for (;; s++, digits++) {
            uint32_t d;
            if (*s >= '0' && *s <= '9')
                d = (uint32_t)(*s - '0');
            else if (radix == 16 && (*s | 32) >= 'a' && (*s | 32) <= 'f')
                d = (uint32_t)((*s | 32) - 'a') + 10;
            else
                break;
            if (d >= radix || v > (0xffffffffu - d) / radix)
                return 0;
            v = v * radix + d;
        }
        if (!digits || n == 4)
            return 0;
        part[n++] = v;
        if (*s != '.')
            break;
        s++;
    }
    if (*s && *s != ' ' && *s != '\t' && *s != '\r' && *s != '\n')
        return 0;

    if (network) {                              /* inet_network: the parts are bytes, from the low end */
        uint32_t v = 0;
        for (int i = 0; i < n; i++) {
            if (part[i] > 255)
                return 0;
            v = v << 8 | part[i];
        }
        *out = v;
        return 1;
    }
    uint32_t v = 0;
    for (int i = 0; i < n - 1; i++) {
        if (part[i] > 255)
            return 0;
        v |= part[i] << (24 - 8 * i);
    }
    if (n > 1 && part[n - 1] >> (32 - 8 * (n - 1)))
        return 0;
    *out = v | part[n - 1];
    return 1;
}

static void format_address(uint32_t a, char *out /* 16 */)
{
    for (int i = 24; i >= 0; i -= 8) {
        uint32_t v = a >> i & 255;
        if (v >= 100)
            *out++ = (char)('0' + v / 100);
        if (v >= 10)
            *out++ = (char)('0' + v / 10 % 10);
        *out++ = (char)('0' + v % 10);
        if (i)
            *out++ = '.';
    }
    *out = 0;
}

static uint32_t class_shift(uint32_t a)
{
    return !(a & 0x80000000u) ? 24 : !(a & 0x40000000u) ? 16 : 8;
}

static void make_hostent(call_t *c, const char *name, uint32_t address)
{
    uint32_t at = c->x->area;
    uint8_t *b = guest(at, B_SIZE);
    if (!b) {
        c->result = 0;
        return;
    }
    put_string(b + B_HNAME, name, 256);
    put32(b + B_HALIASES, 0);
    put32(b + B_HADDR, address);
    put32(b + B_HADDRLIST, at + B_HADDR);
    put32(b + B_HADDRLIST + 4, 0);
    put32(b + B_HOSTENT, at + B_HNAME);
    put32(b + B_HOSTENT + 4, at + B_HALIASES);
    put32(b + B_HOSTENT + 8, 2);
    put32(b + B_HOSTENT + 12, 4);
    put32(b + B_HOSTENT + 16, at + B_HADDRLIST);
    store_herrno(c->x, 0);
    c->result = at + B_HOSTENT;
}

static void no_host(call_t *c, int why)
{
    store_herrno(c->x, (uint32_t)why);
    c->result = 0;
}

/* -NET_EINPROGRESS from the stack: wait for it */
static void wait_name(call_t *c)
{
    if (broken(c)) {
        store_errno(c->x, E_INTR);
        no_host(c, NET_TRY_AGAIN);
        return;
    }
    wait_for(c, W_NAME, 0);
}

static void do_gethostbyname(call_t *c)
{
    char name[NAME_MOST];
    uint32_t address;

    if (!string(c->a[A0], name, sizeof name) || !name[0]) {
        no_host(c, NET_HOST_NOT_FOUND);
        return;
    }
    if (name[0] >= '0' && name[0] <= '9' && parse_address(name, &address, 0)) {
        make_hostent(c, name, address);
        return;
    }
    if (same_word(name, "localhost")) {
        make_hostent(c, "localhost", 0x7f000001);
        return;
    }
    if (same_word(name, net_hostname()) && net_local_address()) {
        make_hostent(c, name, net_local_address());
        return;
    }
    int e = net_resolve(name, &address);
    if (!e)
        make_hostent(c, name, address);
    else if (e == -NET_EINPROGRESS)
        wait_name(c);
    else
        no_host(c, -e);
}

static void do_gethostbyaddr(call_t *c)
{
    char name[NAME_MOST];
    const uint8_t *p = c->a[D0] == 4 && c->a[D1] == 2 ? guest_in(c->a[A0], 4) : 0;

    if (!p) {
        no_host(c, NET_HOST_NOT_FOUND);
        return;
    }
    uint32_t address = get32(p);
    if (address >> 24 == 127) {
        make_hostent(c, "localhost", address);
        return;
    }
    int e = net_reverse(address, name, sizeof name);
    if (!e)
        make_hostent(c, name, address);
    else if (e == -NET_EINPROGRESS)
        wait_name(c);
    else
        no_host(c, -e);
}

static const struct {
    const char *name;
    uint16_t port;
    uint8_t tcp, udp;
} services[] = {
    { "echo", 7, 1, 1 }, { "daytime", 13, 1, 1 }, { "ftp-data", 20, 1, 0 }, { "ftp", 21, 1, 0 }, { "ssh", 22, 1, 0 },
    { "telnet", 23, 1, 0 }, { "smtp", 25, 1, 0 }, { "time", 37, 1, 1 }, { "domain", 53, 1, 1 }, { "tftp", 69, 0, 1 },
    { "gopher", 70, 1, 0 }, { "finger", 79, 1, 0 }, { "http", 80, 1, 0 }, { "pop3", 110, 1, 0 }, { "auth", 113, 1, 0 },
    { "nntp", 119, 1, 0 }, { "ntp", 123, 0, 1 }, { "imap", 143, 1, 0 }, { "irc", 194, 1, 0 }, { "https", 443, 1, 0 }
};

static void do_getserv(call_t *c, int by_port)
{
    char name[32], proto[8];
    uint32_t proto_at = by_port ? c->a[A0] : c->a[A1], at = c->x->area;
    uint8_t *b = guest(at, B_SIZE);

    c->result = 0;
    proto[0] = 0;
    if (!b || (proto_at && !string(proto_at, proto, sizeof proto)) || (!by_port && !string(c->a[A0], name, sizeof name)))
        return;
    for (uint32_t i = 0; i < sizeof services / sizeof services[0]; i++) {
        if (by_port ? (c->a[D0] & 0xffff) != services[i].port : !same_word(name, services[i].name))
            continue;
        const char *p = proto[0] ? proto : services[i].tcp ? "tcp" : "udp";
        if (!((same_word(p, "tcp") && services[i].tcp) || (same_word(p, "udp") && services[i].udp)))
            continue;
        put_string(b + B_SNAME, services[i].name, 32);
        put_string(b + B_SPROTO, same_word(p, "tcp") ? "tcp" : "udp", 8);
        put32(b + B_SALIASES, 0);
        put32(b + B_SERVENT, at + B_SNAME);
        put32(b + B_SERVENT + 4, at + B_SALIASES);
        put32(b + B_SERVENT + 8, services[i].port);
        put32(b + B_SERVENT + 12, at + B_SPROTO);
        c->result = at + B_SERVENT;
        return;
    }
}

static void do_getproto(call_t *c, int by_number)
{
    static const struct { const char *name; uint8_t number; } protocols[] =
        { { "ip", 0 }, { "icmp", 1 }, { "tcp", 6 }, { "udp", 17 } };
    char name[16];
    uint32_t at = c->x->area;
    uint8_t *b = guest(at, B_SIZE);

    c->result = 0;
    if (!b || (!by_number && !string(c->a[A0], name, sizeof name)))
        return;
    for (uint32_t i = 0; i < sizeof protocols / sizeof protocols[0]; i++) {
        if (by_number ? c->a[D0] != protocols[i].number : !same_word(name, protocols[i].name))
            continue;
        put_string(b + B_PNAME, protocols[i].name, 16);
        put32(b + B_PALIASES, 0);
        put32(b + B_PROTOENT, at + B_PNAME);
        put32(b + B_PROTOENT + 4, at + B_PALIASES);
        put32(b + B_PROTOENT + 8, protocols[i].number);
        c->result = at + B_PROTOENT;
        return;
    }
}

/* ---- SocketBaseTagList ------------------------------------------------------------------------------------------ */

static const char *error_text(uint32_t e)
{
    static const struct { uint8_t e; const char *text; } texts[] = {
        { 0, "No error" }, { 4, "Interrupted system call" }, { 9, "Bad file descriptor" }, { 12, "Cannot allocate memory" },
        { 13, "Permission denied" }, { 22, "Invalid argument" }, { 24, "Too many open files" }, { 32, "Broken pipe" },
        { 35, "Resource temporarily unavailable" }, { 36, "Operation now in progress" },
        { 37, "Operation already in progress" }, { 40, "Message too long" }, { 42, "Protocol not available" },
        { 43, "Protocol not supported" }, { 45, "Operation not supported" }, { 47, "Address family not supported" },
        { 48, "Address already in use" }, { 49, "Can't assign requested address" }, { 50, "Network is down" },
        { 51, "Network is unreachable" }, { 53, "Software caused connection abort" }, { 54, "Connection reset by peer" },
        { 55, "No buffer space available" }, { 56, "Socket is already connected" }, { 57, "Socket is not connected" },
        { 58, "Can't send after socket shutdown" }, { 60, "Operation timed out" }, { 61, "Connection refused" },
        { 65, "No route to host" }
    };
    for (uint32_t i = 0; i < sizeof texts / sizeof texts[0]; i++)
        if (texts[i].e == e)
            return texts[i].text;
    return "Unknown error";
}

static const char *herror_text(uint32_t e)
{
    return e == 0 ? "No error" : e == NET_HOST_NOT_FOUND ? "Unknown host" : e == NET_TRY_AGAIN ? "Host name lookup failure" :
           e == NET_NO_RECOVERY ? "Unknown server error" : e == NET_NO_DATA ? "No address associated with name" :
           "Unknown resolver error";
}

/* one tag: 0, or -1 if it cannot be done. slot: where the value is */
static int base_tag(call_t *c, uint32_t code, int set, uint32_t slot)
{
    ctx_t *x = c->x;
    uint32_t v = 0, *mask = 0;

    if ((set || code == 14 || code == 15) && peek32(slot, &v))
        return -1;
    switch (code) {
    case 1: mask = &x->breakmask; break;
    case 2: mask = &x->sigio; break;
    case 3: mask = &x->sigurg; break;
    case 4: mask = &x->sigevent; break;
    case 10: case 11: case 12: case 13: mask = &x->log[code - 10]; break;
    case 6:
        if (!set)
            return poke32(slot, x->error);
        store_errno(x, v);
        return 0;
    case 7:
        if (!set)
            return poke32(slot, x->herror);
        store_herrno(x, v);
        return 0;
    case 8:
        if (!set)
            return poke32(slot, FDS);
        return v <= FDS ? 0 : -1;
    case 9:                                     /* a descriptor callback: not offered */
        return set && v ? -1 : set ? 0 : poke32(slot, 0);
    case 14: case 15: case 16: case 17: case 18: case 29: {
        uint8_t *b = guest(x->area + B_ERRSTR, 80);
        if (set || !b)
            return -1;
        put_string(b, code == 14 ? error_text(v) : code == 15 ? herror_text(v) :
                      code == 29 ? "bsdsocket.library (BareMetal1200)" : "Unknown error", 80);
        return poke32(slot, x->area + B_ERRSTR);
    }
    case 21: case 22: case 24:
        if (!set)
            return poke32(slot, x->errno_ptr);
        x->errno_ptr = v;
        x->errno_size = code == 21 ? 1 : code == 22 ? 2 : 4;
        return 0;
    case 25:
        if (!set)
            return poke32(slot, x->herrno_ptr);
        x->herrno_ptr = v;
        return 0;
    default:
        return !set && code >= 40 && code < 80 ? poke32(slot, 0) : -1;     /* SBTC_HAVE_...: none of them */
    }
    if (!set)
        return poke32(slot, *mask);
    *mask = v;
    return 0;
}

static void do_taglist(call_t *c)
{
    uint32_t at = c->a[A0], n = 0;

    for (int guard = 0; guard < 500; guard++) {
        uint32_t tag, data;
        if (peek32(at, &tag))
            break;
        if (tag == 0) {                         /* TAG_DONE */
            c->result = 0;
            return;
        }
        if (peek32(at + 4, &data))
            break;
        if (tag == 1) {                         /* TAG_IGNORE */
            at += 8;
        } else if (tag == 2) {                  /* TAG_MORE */
            at = data;
        } else if (tag == 3) {                  /* TAG_SKIP */
            at += 8 + 8 * data;
        } else {
            n++;
            if (!(tag & 0x80000000u) || base_tag(c, tag >> 1 & 0x3fff, tag & 1, tag & 0x8000 ? data : at + 4))
                break;
            at += 8;
        }
    }
    c->result = n ? n : 1;                      /* which tag it was */
}

/* ---- the openers ------------------------------------------------------------------------------------------------ */

static void ctx_free(ctx_t *x)
{
    for (int fd = 0; fd < FDS; fd++)
        fd_close(x, fd);
    for (int i = 0; i < SOCKS; i++)
        if (sock[i].owner == (int)(x - ctx))
            sock[i].owner = -1;
    x->used = 0;
    x->waiting = W_NONE;
    x->pending = 0;
    pending_bits &= ~(1u << (x - ctx));
}

static uint32_t ctx_open(uint32_t task, uint32_t wake, uint32_t area)
{
    for (int i = 0; i < CTXS; i++) {
        ctx_t *x = &ctx[i];
        if (x->used)
            continue;
        uint16_t generation = x->generation;
        zero(x, sizeof *x);
        x->used = 1;
        x->generation = generation + 1;
        x->task = task;
        x->wake = wake;
        x->area = area;
        x->breakmask = BREAK_C;
        for (int fd = 0; fd < FDS; fd++)
            x->fd[fd] = -1;
        return (uint32_t)x->generation << 8 | (uint32_t)(i + 1);
    }
    return 0;
}

static ctx_t *ctx_of(uint32_t id)
{
    uint32_t i = (id & 0xff) - 1;
    if (i >= CTXS || !ctx[i].used || ctx[i].generation != id >> 8)
        return 0;
    return &ctx[i];
}

/* ---- a request -------------------------------------------------------------------------------------------------- */

static void call(call_t *c, uint32_t function)
{
    ctx_t *x = c->x;
    sock_t *s;
    char text[64];
    uint32_t v;

    switch (function) {
    case F_SOCKET: do_socket(c); break;
    case F_BIND: {
        net_addr_t a;
        if (!(s = sock_of(c, c->a[D0])) || get_address(c, c->a[A0], c->a[D1], &a))
            break;
        int e = net_bind(s->h, &a);
        if (e)
            fail(c, -e);
        else
            c->result = 0;
        break;
    }
    case F_LISTEN: {
        if (!(s = sock_of(c, c->a[D0])))
            break;
        int e = s->type == NET_TCP ? net_listen(s->h, (int32_t)c->a[D1] < 1 ? 1 : c->a[D1] > 16 ? 16 : (int)c->a[D1])
                                   : -NET_EOPNOTSUPP;
        if (e)
            fail(c, -e);
        else
            s->listening = 1, c->result = 0;
        break;
    }
    case F_ACCEPT: if ((s = sock_of(c, c->a[D0]))) do_accept(c, s); break;
    case F_CONNECT: if ((s = sock_of(c, c->a[D0]))) do_connect(c, s); break;
    case F_SENDTO: if ((s = sock_of(c, c->a[D0]))) do_send(c, s, 1); break;
    case F_SEND: if ((s = sock_of(c, c->a[D0]))) do_send(c, s, 0); break;
    case F_RECVFROM: if ((s = sock_of(c, c->a[D0]))) do_recv(c, s, 1); break;
    case F_RECV: if ((s = sock_of(c, c->a[D0]))) do_recv(c, s, 0); break;
    case F_SHUTDOWN: {
        if (!(s = sock_of(c, c->a[D0])))
            break;
        int e = c->a[D1] <= 2 ? net_shutdown(s->h, (int)c->a[D1]) : -NET_EINVAL;
        if (e)
            fail(c, -e);
        else
            c->result = 0;
        dirty = 1;
        break;
    }
    case F_SETSOCKOPT: if ((s = sock_of(c, c->a[D0]))) do_setsockopt(c, s); break;
    case F_GETSOCKOPT: if ((s = sock_of(c, c->a[D0]))) do_getsockopt(c, s); break;
    case F_GETSOCKNAME:
    case F_GETPEERNAME: {
        net_addr_t a = { 0, 0 };
        if (!(s = sock_of(c, c->a[D0])))
            break;
        int e = net_name(s->h, function == F_GETPEERNAME, &a);
        if (e) {
            fail(c, -e);
        } else {
            put_address(c->a[A0], c->a[A1], &a);
            c->result = 0;
        }
        break;
    }
    case F_IOCTLSOCKET: if ((s = sock_of(c, c->a[D0]))) do_ioctl(c, s); break;
    case F_CLOSESOCKET:
        if (sock_of(c, c->a[D0])) {
            fd_close(x, (int)c->a[D0]);
            c->result = 0;
        }
        break;
    case F_WAITSELECT: do_waitselect(c); break;
    case F_SETSOCKETSIGNALS:
        x->breakmask = c->a[D0];
        x->sigio = c->a[D1];
        x->sigurg = c->a[D2];
        break;
    case F_GETDTABLESIZE: c->result = FDS; break;
    case F_OBTAINSOCKET: do_obtain(c); break;
    case F_RELEASESOCKET: do_release(c, 0); break;
    case F_RELEASECOPYOFSOCKET: do_release(c, 1); break;
    case F_ERRNO: c->result = x->error; break;
    case F_SETERRNOPTR:
        if (c->a[D0] != 1 && c->a[D0] != 2 && c->a[D0] != 4) {
            fail(c, NET_EINVAL);
            break;
        }
        x->errno_ptr = c->a[A0];
        x->errno_size = c->a[D0];
        break;
    case F_INET_NTOA: {
        uint8_t *b = guest(x->area + B_NTOA, 16);
        if (b) {
            format_address(c->a[D0], text);
            put_string(b, text, 16);
            c->result = x->area + B_NTOA;
        }
        break;
    }
    case F_INET_ADDR:
    case F_INET_NETWORK:
        c->result = 0xffffffffu;
        if (string(c->a[A0], text, sizeof text) && parse_address(text, &v, function == F_INET_NETWORK))
            c->result = v;
        break;
    case F_INET_LNAOF:
        c->result = c->a[D0] & (0xffffffffu >> (32 - class_shift(c->a[D0])));
        break;
    case F_INET_NETOF:
        c->result = c->a[D0] >> class_shift(c->a[D0]);
        break;
    case F_INET_MAKEADDR: {
        uint32_t net = c->a[D0], host = c->a[D1];
        c->result = net < 128 ? net << 24 | (host & 0xffffff) : net < 65536 ? net << 16 | (host & 0xffff) :
                    net < 16777216 ? net << 8 | (host & 0xff) : net | host;
        break;
    }
    case F_GETHOSTBYNAME: do_gethostbyname(c); break;
    case F_GETHOSTBYADDR: do_gethostbyaddr(c); break;
    case F_GETNETBYNAME:
    case F_GETNETBYADDR:
        c->result = 0;
        break;
    case F_GETSERVBYNAME: do_getserv(c, 0); break;
    case F_GETSERVBYPORT: do_getserv(c, 1); break;
    case F_GETPROTOBYNAME: do_getproto(c, 0); break;
    case F_GETPROTOBYNUMBER: do_getproto(c, 1); break;
    case F_VSYSLOG: c->result = 0; break;
    case F_DUP2SOCKET: do_dup2(c); break;
    case F_GETHOSTNAME: {
        uint8_t *b = (int32_t)c->a[D0] > 0 ? guest(c->a[A0], 1) : 0;
        const char *name = net_hostname();
        if (!b) {
            fail(c, NET_EINVAL);
            break;
        }
        for (uint32_t i = 0;; i++) {
            if (!(b = guest(c->a[A0] + i, 1)))
                break;
            *b = i + 1 < c->a[D0] ? (uint8_t)name[i] : 0;
            if (!*b)
                break;
        }
        c->result = 0;
        break;
    }
    case F_GETHOSTID: c->result = net_local_address(); break;
    case F_SOCKETBASETAGLIST: do_taglist(c); break;
    case F_GETSOCKETEVENTS: do_getevents(c); break;
    default:                                    /* sendmsg, recvmsg and whatever lies beyond the table */
        fail(c, NET_EOPNOTSUPP);
        break;
    }
}

static void request_at(uint32_t address)
{
    uint8_t *r = guest(address, RQ_SIZE);
    if (!r)
        return;

    call_t c;
    zero(&c, sizeof c);
    for (int i = 0; i < 8; i++)
        c.a[i] = get32(r + RQ_ARGS + 4 * i);
    c.retry = get16(r + RQ_FLAGS) & RETRY;
    c.got = get32(r + RQ_GOT);
    uint32_t function = get16(r + RQ_FUNC);

    if (function == F_OPEN) {
        c.result = ctx_open(get32(r + RQ_TASK), c.a[D0], c.a[A0]);
    } else if (!(c.x = ctx_of(get32(r + RQ_CTX)))) {
        c.result = 0xffffffffu;
    } else if (function == F_CLOSE) {
        ctx_free(c.x);
    } else {
        ctx_t *x = c.x;
        x->task = get32(r + RQ_TASK);
        x->waiting = W_NONE;
        if (!c.retry) {
            x->progress = 0;
            x->timed = 0;
        }
        call(&c, function);
        if (c.status == ST_WAIT) {
            waiters++;
        } else if (c.status == ST_DONE) {
            x->timed = 0;
        }
    }

    put32(r + RQ_RESULT, c.result);
    put32(r + RQ_STATUS, c.status);
    put32(r + RQ_WAITMASK, c.waitmask);
    put32(r + RQ_SETSIGS, c.setsigs);
    put32(r + RQ_CLRSIGS, c.clrsigs);
}

/* ---- the board --------------------------------------------------------------------------------------------------- */

/* autoconfig, as board_nibbles in start_h6.c; all but the first two are upside down */
const uint8_t h6_bsd_nibbles[0x30] = {
    /* 00 */ 0xd, 0x1,                             /* Zorro II, with a diagnostic area; 64 KB */
    /* 04 */ 0xe, 0xc,                             /* product 0x13 */
    /* 08 */ 0xf, 0xf, 0xf, 0xf,                   /* not memory */
    /* 10 */ 0x9, 0x2, 0x8, 0xc,                   /* manufacturer 0x6d73 */
    /* 18 */ 0xe, 0x1, 0xf, 0x5, 0x1, 0x4, 0x9, 0x4,
    /* 28 */ 0xf, 0xe, 0xf, 0xf,                   /* er_InitDiagVec 0x0100 */
    /* 30 */ 0xf, 0xf, 0xf, 0xf, 0xf, 0xf, 0xf, 0xf,
};

void h6_bsd_reset(void)
{
    zero(sock, sizeof sock);
    for (int i = 0; i < CTXS; i++) {
        ctx[i].used = 0;
        ctx[i].waiting = W_NONE;
        ctx[i].pending = 0;
    }
    for (int i = 0; i < RELEASED; i++)
        released[i].sock = -1;
    zero(by_handle, sizeof by_handle);
    pending_bits = 0;
    event_ctx = -1;
    unique_id = UNIQUE_FIRST;
    dirty = waiters = 0;
    base = 0;
    if (present)
        net_reset();
    /* the stack may be up (a NIC was found), but a configuration can still say its Amiga does not have one */
    present = net_present() && network_allowed;
}

void h6_bsd_allow_network(int allow)
{
    network_allowed = allow;
}

int h6_bsd_present(void)
{
    return present;
}

void h6_bsd_placed(uint32_t address)
{
    base = address;
    say("[H6] bsdsocket.library at 0x%08x\n", address);
}

int h6_bsd_address(uint64_t far)
{
    return base && far >= base && far < (uint64_t)base + 0x10000u;
}

/* the first context with signals to deliver */
static void next_event(void)
{
    event_ctx = -1;
    for (int i = 0; i < CTXS; i++)
        if (pending_bits & 1u << i) {
            event_ctx = i;
            return;
        }
}

uint64_t h6_bsd_read(uint64_t far, int size)
{
    uint64_t v = 0;

    for (int i = 0; i < size && i < 8; i++) {
        uint32_t reg = (uint32_t)(far + i) - base;
        uint8_t byte = 0;
        if (reg >= DIAG_AT && reg - DIAG_AT < sizeof bsdsocket_rom) {
            byte = bsdsocket_rom[reg - DIAG_AT];
        } else if (reg >= REG_EVTASK && reg < REG_EVSIGS + 4) {
            if (reg < REG_EVSIGS) {
                if (reg == REG_EVTASK)
                    next_event();
                if (event_ctx >= 0)
                    byte = (uint8_t)(ctx[event_ctx].task >> (8 * (3 - (reg & 3))));
            } else if (event_ctx >= 0) {
                byte = (uint8_t)(ctx[event_ctx].pending >> (8 * (3 - (reg & 3))));
            }
        }
        v = v << 8 | byte;
    }
    return v;
}

static void acknowledge(uint32_t signals)
{
    if (event_ctx < 0)
        return;
    ctx[event_ctx].pending &= ~signals;
    if (!ctx[event_ctx].pending)
        pending_bits &= ~(1u << event_ctx);
}

void h6_bsd_write(uint64_t far, uint64_t value, int size)
{
    static uint32_t high[2];
    uint32_t reg = (uint32_t)far - base;
    uint32_t which = reg >= REG_EVACK;
    uint32_t at = which ? REG_EVACK : REG_REQUEST, v;

    if (reg == at && size == 4) {
        v = (uint32_t)value;
    } else if (reg == at && size == 2) {        /* a long as two words */
        high[which] = (uint32_t)value << 16;
        return;
    } else if (reg == at + 2 && size == 2) {
        v = high[which] | (uint32_t)(value & 0xffff);
    } else {
        return;
    }
    if (which)
        acknowledge(v);
    else
        request_at(v);
}
