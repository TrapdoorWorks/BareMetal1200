/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * bsd_h6.c on a PC, over the pretend network of net_fake.c. The test plays the Amiga: its memory is an array, its tasks
 * are a few structures with a signal word, and what bsdsocket/bsdsocket.s does around the board is done here in C.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../h6/bsd_h6.h"
#include "../h6/net_host.h"

#ifdef __SANITIZE_ADDRESS__
#include <sanitizer/asan_interface.h>
#else
#define ASAN_POISON_MEMORY_REGION(a, n) ((void)(a), (void)(n))
#endif

extern uint32_t fake_ms;
extern int fake_open;

#define TOP     0x200000u
#define BOARD   0xe90000u
#define TASKS   12
#define CTRL_C  0x1000u
#define WAKE    0x80000000u

enum { SOCKET, BIND, LISTEN, ACCEPT, CONNECT, SENDTO, SEND, RECVFROM, RECV, SHUTDOWN, SETSOCKOPT, GETSOCKOPT,
       GETSOCKNAME, GETPEERNAME, IOCTL, CLOSE, WAITSELECT, SETSIGNALS, DTABLESIZE, OBTAIN, RELEASE, RELEASECOPY, ERRNO,
       SETERRNOPTR, NTOA, ADDR, LNAOF, NETOF, MAKEADDR, NETWORK, HOSTBYNAME, HOSTBYADDR, NETBYNAME, NETBYADDR,
       SERVBYNAME, SERVBYPORT, PROTOBYNAME, PROTOBYNUMBER, VSYSLOG, DUP2, SENDMSG, RECVMSG, HOSTNAME, HOSTID, TAGLIST,
       EVENTS };

static uint8_t *mem;
static int checks, failures;

#define CHECK(x) do { checks++; if (!(x)) { failures++; printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

static uint32_t g32(uint32_t a) { return (uint32_t)mem[a] << 24 | mem[a + 1] << 16 | mem[a + 2] << 8 | mem[a + 3]; }
static void p32(uint32_t a, uint32_t v) { mem[a] = v >> 24; mem[a + 1] = v >> 16; mem[a + 2] = v >> 8; mem[a + 3] = v; }
static void p16(uint32_t a, uint32_t v) { mem[a] = v >> 8; mem[a + 1] = v; }

typedef struct {
    uint32_t task, rq, data, ctx, sig;
    int waiting, done;
    uint32_t result;
} task_t;

static task_t t[TASKS];

/* the INT2 server */
static void interrupt(void)
{
    while (h6_bsd_irq()) {
        uint32_t task = (uint32_t)h6_bsd_read(BOARD + 0x4010, 4);
        if (!task)
            break;
        uint32_t sigs = (uint32_t)h6_bsd_read(BOARD + 0x4014, 4);
        h6_bsd_write(BOARD + 0x4018, sigs, 4);
        for (int i = 0; i < TASKS; i++)
            if (t[i].task == task)
                t[i].sig |= sigs;
    }
}

static void tick(void)
{
    fake_ms += 5;
    h6_bsd_poll();
    interrupt();
}

static void open_task(int i)
{
    task_t *k = &t[i];
    k->task = 0x2000 + 0x100 * i;
    k->rq = 0x4000 + 0x100 * i;
    k->data = 0x40000 + 0x10000 * i;
    k->sig = 0;
    memset(mem + k->rq, 0, 68);
    p16(k->rq, 100);
    p32(k->rq + 40, k->task);
    p32(k->rq + 8, WAKE);
    p32(k->rq + 24, k->data + 0xf000);          /* the library's buffers */
    h6_bsd_write(BOARD + 0x4000, k->rq, 4);
    k->ctx = g32(k->rq + 48);
}

static void issue(task_t *k)
{
    h6_bsd_write(BOARD + 0x4000, k->rq, 4);
    k->done = g32(k->rq + 52) == 0;
    k->waiting = g32(k->rq + 52) == 1;
    if (k->done) {
        uint32_t set = g32(k->rq + 60), clr = g32(k->rq + 64);
        k->sig = (k->sig & ~(set | clr)) | set;
        k->result = g32(k->rq + 48);
    }
}

/* begin a call; the arguments are d0-d3 and a0-a3 */
static void start(int i, int fn, uint32_t d0, uint32_t d1, uint32_t d2, uint32_t d3, uint32_t a0, uint32_t a1,
                  uint32_t a2, uint32_t a3)
{
    task_t *k = &t[i];
    uint32_t a[8] = { d0, d1, d2, d3, a0, a1, a2, a3 };
    p16(k->rq, fn);
    p16(k->rq + 2, 0);
    p32(k->rq + 4, k->ctx);
    for (int n = 0; n < 8; n++)
        p32(k->rq + 8 + 4 * n, a[n]);
    p32(k->rq + 40, k->task);
    p32(k->rq + 44, k->sig);
    issue(k);
}

/* go on with it if it can; 1 when it has returned */
static int step(int i)
{
    task_t *k = &t[i];
    if (k->done)
        return 1;
    if (k->waiting) {
        uint32_t mask = g32(k->rq + 56), got = k->sig & (mask | WAKE);
        if (!got)
            return 0;
        k->sig &= ~got;
        p32(k->rq + 44, got & mask);
    } else {
        p32(k->rq + 44, 0);
    }
    p16(k->rq + 2, 1);
    issue(k);
    return k->done;
}

static uint32_t finish(int i)
{
    for (int n = 0; n < 2000; n++) {
        if (step(i))
            return t[i].result;
        tick();
    }
    printf("FAIL: task %d never returns\n", i);
    failures++;
    return 0xdeadu;
}

static uint32_t call(int i, int fn, uint32_t d0, uint32_t d1, uint32_t d2, uint32_t d3, uint32_t a0, uint32_t a1)
{
    start(i, fn, d0, d1, d2, d3, a0, a1, 0, 0);
    return finish(i);
}

#define CALL0(i, f)             call(i, f, 0, 0, 0, 0, 0, 0)
#define ERR(i)                  CALL0(i, ERRNO)

static void address(uint32_t at, uint32_t ip, int port)
{
    memset(mem + at, 0, 16);
    mem[at] = 16;
    mem[at + 1] = 2;
    p16(at + 2, port);
    p32(at + 4, ip);
}

static int new_socket(int i) { return (int)call(i, SOCKET, 2, 1, 0, 0, 0, 0); }

static int listener(int i, int port, int backlog)
{
    int s = new_socket(i);
    address(t[i].data, 0, port);
    CHECK(call(i, BIND, s, 16, 0, 0, t[i].data, 0) == 0);
    CHECK(call(i, LISTEN, s, backlog, 0, 0, 0, 0) == 0);
    return s;
}

static int connected(int i, int port)
{
    int s = new_socket(i);
    address(t[i].data, 0x7f000001, port);
    CHECK(call(i, CONNECT, s, 16, 0, 0, t[i].data, 0) == 0);
    return s;
}

static int accept_one(int i, int l)
{
    p32(t[i].data + 32, 16);
    return (int)call(i, ACCEPT, l, 0, 0, 0, t[i].data + 16, t[i].data + 32);
}

static uint32_t send_(int i, int s, const char *text)
{
    strcpy((char *)mem + t[i].data + 0x100, text);
    return call(i, SEND, s, (uint32_t)strlen(text), 0, 0, t[i].data + 0x100, 0);
}

static uint32_t recv_(int i, int s, uint32_t most, uint32_t flags)
{
    memset(mem + t[i].data + 0x200, 0, most + 1);
    return call(i, RECV, s, most, flags, 0, t[i].data + 0x200, 0);
}

#define GOT(i) ((char *)mem + t[i].data + 0x200)

static void ioctl_(int i, int s, uint32_t req, uint32_t v)
{
    p32(t[i].data + 48, v);
    CHECK(call(i, IOCTL, s, req, 0, 0, t[i].data + 48, 0) == 0);
}

/* WaitSelect on a read set (and write set), ms < 0 for no timeout; signals in and out in *sigs */
static void select_start(int i, uint32_t readset, uint32_t writeset, int ms, uint32_t *sigs)
{
    uint32_t d = t[i].data;
    p32(d + 0x300, readset);
    p32(d + 0x304, 0);
    p32(d + 0x308, writeset);
    p32(d + 0x30c, 0);
    p32(d + 0x310, ms / 1000);
    p32(d + 0x314, ms % 1000 * 1000);
    p32(d + 0x318, sigs ? *sigs : 0);
    start(i, WAITSELECT, 64, sigs ? d + 0x318 : 0, 0, 0, d + 0x300, d + 0x308, 0, ms >= 0 ? d + 0x310 : 0);
}

#define READSET(i)  g32(t[i].data + 0x300)
#define WRITESET(i) g32(t[i].data + 0x308)
#define SIGSOUT(i)  g32(t[i].data + 0x318)

static void reset(void)
{
    h6_bsd_reset();
    h6_bsd_placed(BOARD);
    for (int i = 0; i < TASKS; i++)
        open_task(i);
}

static void test_basics(void)
{
    reset();
    CHECK(t[0].ctx != 0 && t[1].ctx != 0 && t[0].ctx != t[1].ctx);
    CHECK(CALL0(0, DTABLESIZE) == 64);
    int l = listener(0, 2323, 8);
    CHECK(l == 0);
    address(t[0].data, 0, 2323);
    int s2 = new_socket(0);
    CHECK((int)call(0, BIND, s2, 16, 0, 0, t[0].data, 0) == -1 && ERR(0) == 48);
    CHECK(call(0, CLOSE, s2, 0, 0, 0, 0, 0) == 0);

    ioctl_(0, l, 0x8004667e, 1);
    CHECK(accept_one(0, l) == -1 && ERR(0) == 35);
    ioctl_(0, l, 0x8004667e, 0);

    /* accept waits, and a connection wakes it */
    p32(t[0].data + 32, 16);
    start(0, ACCEPT, l, 0, 0, 0, t[0].data + 16, t[0].data + 32, 0, 0);
    CHECK(t[0].waiting);
    int c = connected(1, 2323);
    int a = (int)finish(0);
    CHECK(a == 1);
    CHECK(g32(t[0].data + 16 + 4) == 0x7f000001 && g32(t[0].data + 32) == 16);

    CHECK(send_(1, c, "hello") == 5);
    CHECK(recv_(0, a, 100, 2 /* MSG_PEEK */) == 5 && !strcmp(GOT(0), "hello"));
    ioctl_(0, a, 0x4004667f, 0);
    CHECK(g32(t[0].data + 48) == 5);
    CHECK(recv_(0, a, 3, 0) == 3 && !strcmp(GOT(0), "hel"));
    CHECK(recv_(0, a, 100, 0) == 2 && !strcmp(GOT(0), "lo"));
    CHECK((int)recv_(0, a, 100, 0x80 /* MSG_DONTWAIT */) == -1 && ERR(0) == 35);

    /* into Zorro III memory: all of it, and not a byte past its end */
    uint8_t *z3 = calloc(64, 1);
    h6_bsd_fast32((uintptr_t)z3, 0x40000000, 64);
    CHECK(send_(1, c, "zorro") == 5);
    CHECK((int)call(0, RECV, a, 5, 0, 0, 0x40000000 + 60, 0) == -1 && ERR(0) == 22);
    CHECK(call(0, RECV, a, 5, 0, 0, 0x40000000 + 59, 0) == 5 && !memcmp(z3 + 59, "zorro", 5));
    h6_bsd_fast32(0, 0, 0);
    free(z3);

    /* a blocking recv */
    start(0, RECV, a, 100, 0, 0, t[0].data + 0x200, 0, 0, 0);
    CHECK(t[0].waiting);
    for (int n = 0; n < 10; n++)
        tick();
    CHECK(!step(0));
    CHECK(send_(1, c, "x") == 1);
    CHECK(finish(0) == 1);

    /* and one that Ctrl-C ends; the signal stays */
    start(0, RECV, a, 100, 0, 0, t[0].data + 0x200, 0, 0, 0);
    t[0].sig |= CTRL_C;
    CHECK((int)finish(0) == -1 && ERR(0) == 4 && (t[0].sig & CTRL_C));
    t[0].sig = 0;

    /* SO_RCVTIMEO */
    p32(t[0].data + 48, 0);
    p32(t[0].data + 52, 200000);
    CHECK(call(0, SETSOCKOPT, a, 0xffff, 0x1006, 8, t[0].data + 48, 0) == 0);
    uint32_t before = fake_ms;
    CHECK((int)recv_(0, a, 10, 0) == -1 && ERR(0) == 35);
    CHECK(fake_ms - before >= 200 && fake_ms - before < 400);

    /* names */
    p32(t[0].data + 60, 16);
    CHECK(call(0, GETPEERNAME, a, 0, 0, 0, t[0].data + 64, t[0].data + 60) == 0);
    CHECK(g32(t[0].data + 68) == 0x7f000001);

    /* the other end goes */
    CHECK(call(1, CLOSE, c, 0, 0, 0, 0, 0) == 0);
    CHECK(recv_(0, a, 10, 0) == 0);
    CHECK((int)send_(0, a, "late") == -1 && ERR(0) == 32);
    CHECK((int)call(0, CLOSE, 9, 0, 0, 0, 0, 0) == -1 && ERR(0) == 9);
    CHECK((int)call(0, SEND, 9, 0, 0, 0, 0, 0) == -1 && ERR(0) == 9);
    CHECK(call(0, CLOSE, a, 0, 0, 0, 0, 0) == 0);
    CHECK(call(0, CLOSE, l, 0, 0, 0, 0, 0) == 0);
    CHECK(fake_open == 0);
}

static void test_big(void)
{
    reset();
    int l = listener(0, 80, 4), c = connected(1, 80), a = accept_one(0, l);
    uint32_t total = 30000, got = 0;
    for (uint32_t i = 0; i < total; i++)
        mem[t[1].data + 0x1000 + i] = (uint8_t)(i * 7);
    start(1, SEND, c, total, 0, 0, t[1].data + 0x1000, 0, 0, 0);
    /* MSG_WAITALL on the other side */
    start(0, RECV, a, total, 0x40, 0, t[0].data + 0x1000, 0, 0, 0);
    for (int n = 0; n < 2000 && !(t[0].done && t[1].done); n++) {
        step(0);
        step(1);
        tick();
    }
    CHECK(t[0].done && t[1].done);
    CHECK(t[1].result == total);
    got = t[0].result;
    CHECK(got == total);
    CHECK(!memcmp(mem + t[0].data + 0x1000, mem + t[1].data + 0x1000, total));

    /* non-blocking: a part is taken, then none */
    ioctl_(1, c, 0x8004667e, 1);
    CHECK(call(1, SEND, c, total, 0, 0, t[1].data + 0x1000, 0) == 4096);
    CHECK((int)call(1, SEND, c, total, 0, 0, t[1].data + 0x1000, 0) == -1 && ERR(1) == 35);
}

static void test_connect(void)
{
    reset();
    int s = new_socket(0);
    address(t[0].data, 0x7f000001, 999);
    CHECK((int)call(0, CONNECT, s, 16, 0, 0, t[0].data, 0) == -1 && ERR(0) == 61);

    int l = listener(1, 25, 4);
    s = new_socket(0);
    ioctl_(0, s, 0x8004667e, 1);
    address(t[0].data, 0x0a000002, 25);
    CHECK((int)call(0, CONNECT, s, 16, 0, 0, t[0].data, 0) == -1 && ERR(0) == 36);
    CHECK((int)call(0, CONNECT, s, 16, 0, 0, t[0].data, 0) == -1 && ERR(0) == 37);
    select_start(0, 0, 1u << s, 2000, 0);
    CHECK(finish(0) == 1 && WRITESET(0) == 1u << s);
    p32(t[0].data + 60, 4);
    CHECK(call(0, GETSOCKOPT, s, 0xffff, 0x1007, 0, t[0].data + 64, t[0].data + 60) == 0 && g32(t[0].data + 64) == 0);
    CHECK((int)call(0, CONNECT, s, 16, 0, 0, t[0].data, 0) == -1 && ERR(0) == 56);
    CHECK(accept_one(1, l) >= 0);

    /* one that never answers: Ctrl-C */
    s = new_socket(0);
    address(t[0].data, 0x0a090909, 25);
    start(0, CONNECT, s, 16, 0, 0, t[0].data, 0, 0, 0);
    for (int n = 0; n < 50; n++) {
        tick();
        step(0);
    }
    CHECK(!t[0].done);
    t[0].sig |= CTRL_C;
    CHECK((int)finish(0) == -1 && ERR(0) == 4);
}

static void test_select(void)
{
    reset();
    int l = listener(0, 23, 8);
    uint32_t user = 0x10000, sigs;

    select_start(0, 1u << l, 0, 0, 0);
    CHECK(finish(0) == 0 && READSET(0) == 0);
    uint32_t before = fake_ms;
    select_start(0, 1u << l, 0, 300, 0);
    CHECK(t[0].waiting);
    CHECK(finish(0) == 0 && READSET(0) == 0 && fake_ms - before >= 300 && fake_ms - before < 500);
    select_start(0, 0, 0, 50, 0);
    CHECK(finish(0) == 0);

    /* a signal of the caller's own */
    sigs = user;
    select_start(0, 1u << l, 0, -1, &sigs);
    for (int n = 0; n < 40; n++) {
        tick();
        step(0);
    }
    CHECK(!t[0].done);
    t[0].sig |= user;
    CHECK(finish(0) == 0 && SIGSOUT(0) == user && READSET(0) == 0 && !(t[0].sig & user));

    /* one pending before the call */
    t[0].sig |= user;
    sigs = user | 0x20000;
    select_start(0, 1u << l, 0, -1, &sigs);
    CHECK(t[0].done && t[0].result == 0 && SIGSOUT(0) == user && !(t[0].sig & user));

    /* Ctrl-C */
    sigs = user;
    select_start(0, 1u << l, 0, -1, &sigs);
    t[0].sig |= CTRL_C;
    CHECK((int)finish(0) == -1 && ERR(0) == 4 && SIGSOUT(0) == 0 && (t[0].sig & CTRL_C));
    t[0].sig = 0;

    /* a bad descriptor */
    select_start(0, 1u << 7, 0, 0, 0);
    CHECK((int)finish(0) == -1 && ERR(0) == 9);

    /* five callers and the listener, one WaitSelect: a BBS's shape, and then one more */
    int c[8], a[8], n = 7;
    for (int i = 0; i < n; i++) {
        select_start(0, 1u << l, 0, -1, 0);
        CHECK(t[0].waiting);
        c[i] = connected(1 + i, 23);
        CHECK(finish(0) == 1 && READSET(0) == 1u << l);
        a[i] = accept_one(0, l);
        CHECK(a[i] >= 0);
    }
    uint32_t set = 1u << l;
    for (int i = 0; i < n; i++)
        set |= 1u << a[i];
    for (int i = n - 1; i >= 0; i--) {
        select_start(0, set, 0, -1, 0);
        CHECK(t[0].waiting);
        CHECK(send_(1 + i, c[i], "who") == 3);
        CHECK(finish(0) == 1 && READSET(0) == 1u << a[i]);
        CHECK(recv_(0, a[i], 10, 0) == 3);
    }
    for (int i = 0; i < n; i++)
        CHECK(call(1 + i, CLOSE, c[i], 0, 0, 0, 0, 0) == 0);
    select_start(0, set, 0, -1, 0);
    CHECK(finish(0) == (uint32_t)n);
}

static void test_passing(void)
{
    reset();
    int l = listener(0, 23, 8), c = connected(1, 23), a = accept_one(0, l);
    int32_t id = (int32_t)call(0, RELEASECOPY, a, (uint32_t)-1, 0, 0, 0, 0);
    CHECK(id >= 0x10000);
    CHECK(call(0, CLOSE, a, 0, 0, 0, 0, 0) == 0);
    CHECK((int)call(2, OBTAIN, id + 1, 2, 1, 0, 0, 0) == -1);
    CHECK((int)call(2, OBTAIN, id, 2, 2, 0, 0, 0) == -1);
    int b = (int)call(2, OBTAIN, id, 2, 1, 0, 0, 0);
    CHECK(b == 0);
    CHECK((int)call(2, OBTAIN, id, 2, 1, 0, 0, 0) == -1);
    CHECK(send_(2, b, "new owner") == 9);
    CHECK(recv_(1, c, 100, 0) == 9 && !strcmp(GOT(1), "new owner"));

    /* a chosen number, and the released socket outlives its first owner's library */
    CHECK(call(2, RELEASE, b, 42, 0, 0, 0, 0) == 42);
    CHECK((int)call(2, CLOSE, b, 0, 0, 0, 0, 0) == -1);
    start(2, 101, 0, 0, 0, 0, 0, 0, 0, 0);          /* CloseLibrary */
    CHECK(t[2].done);
    b = (int)call(3, OBTAIN, 42, 2, 1, 0, 0, 0);
    CHECK(b == 0 && send_(1, c, "still") == 5 && recv_(3, b, 10, 0) == 5);

    int d = (int)call(3, DUP2, b, 10, 0, 0, 0, 0);
    CHECK(d == 10 && call(3, CLOSE, b, 0, 0, 0, 0, 0) == 0 && send_(3, 10, "y") == 1);
    start(3, 101, 0, 0, 0, 0, 0, 0, 0, 0);
    CHECK(recv_(1, c, 10, 0) == 1);
    CHECK(recv_(1, c, 10, 0) == 0);                 /* closed with its opener */
    CHECK((int)CALL0(3, ERRNO) == -1);              /* a context that is gone */
}

static void test_events(void)
{
    reset();
    int l = listener(0, 23, 8);
    uint32_t tags = t[0].data + 0x400, ev = t[0].data + 0x500, sig = 0x40000;

    p32(tags, 0x80000000u | 4 << 1 | 1);            /* SBTM_SETVAL(SBTC_SIGEVENTMASK) */
    p32(tags + 4, sig);
    p32(tags + 8, 0x80000000u | 24 << 1 | 1);       /* SBTC_ERRNOLONGPTR */
    p32(tags + 12, t[0].data + 0x520);
    p32(tags + 16, 0x80000000u | 0x8000 | 14 << 1); /* SBTM_GETREF(SBTC_ERRNOSTRPTR) */
    p32(tags + 20, t[0].data + 0x524);
    p32(t[0].data + 0x524, 61);
    p32(tags + 24, 0);
    CHECK(call(0, TAGLIST, 0, 0, 0, 0, tags, 0) == 0);
    CHECK(!strcmp((char *)mem + g32(t[0].data + 0x524), "Connection refused"));
    p32(tags, 0x80000000u | 9999 << 1 | 1);
    p32(tags + 8, 0);
    CHECK(call(0, TAGLIST, 0, 0, 0, 0, tags, 0) == 1);

    CHECK((int)call(0, CLOSE, 50, 0, 0, 0, 0, 0) == -1);
    CHECK(g32(t[0].data + 0x520) == 9);             /* errno where it was asked for */

    p32(t[0].data + 48, 0x01 | 0x08 | 0x40);        /* FD_ACCEPT|FD_READ|FD_CLOSE */
    CHECK(call(0, SETSOCKOPT, l, 0xffff, 0x2001, 4, t[0].data + 48, 0) == 0);
    CHECK((int)call(0, EVENTS, 0, 0, 0, 0, ev, 0) == -1);
    int c = connected(1, 23);
    for (int n = 0; n < 5; n++)
        tick();
    CHECK(t[0].sig & sig);
    t[0].sig &= ~sig;
    CHECK(call(0, EVENTS, 0, 0, 0, 0, ev, 0) == (uint32_t)l && g32(ev) == 0x01);
    CHECK((int)call(0, EVENTS, 0, 0, 0, 0, ev, 0) == -1);
    int a = accept_one(0, l);
    CHECK(send_(1, c, "z") == 1);
    for (int n = 0; n < 5; n++)
        tick();
    CHECK(call(0, EVENTS, 0, 0, 0, 0, ev, 0) == (uint32_t)a && g32(ev) == 0x08);
    CHECK(call(1, CLOSE, c, 0, 0, 0, 0, 0) == 0);
    for (int n = 0; n < 5; n++)
        tick();
    CHECK(call(0, EVENTS, 0, 0, 0, 0, ev, 0) == (uint32_t)a && g32(ev) == 0x40);

    /* FIOASYNC and SBTC_SIGIOMASK */
    CALL0(0, ERRNO);
    CHECK(call(0, SETSIGNALS, CTRL_C, 0x80000, 0, 0, 0, 0) == 0);
    ioctl_(0, l, 0x8004667d, 1);
    t[0].sig = 0;
    connected(1, 23);
    for (int n = 0; n < 5; n++)
        tick();
    CHECK(t[0].sig & 0x80000);
}

static void test_names(void)
{
    reset();
    uint32_t n = t[0].data, h;
    char *s = (char *)mem + n;

    strcpy(s, "192.168.1.20");
    CHECK(call(0, ADDR, 0, 0, 0, 0, n, 0) == 0xc0a80114);
    h = call(0, HOSTBYNAME, 0, 0, 0, 0, n, 0);
    CHECK(h && g32(h + 8) == 2 && g32(h + 12) == 4 && g32(g32(g32(h + 16))) == 0xc0a80114 && !g32(g32(h + 16) + 4));
    CHECK(!strcmp((char *)mem + g32(h), "192.168.1.20") && !g32(g32(h + 4)));
    strcpy(s, "0x7f.1");
    CHECK(call(0, ADDR, 0, 0, 0, 0, n, 0) == 0x7f000001);
    strcpy(s, "1.2.3.256");
    CHECK(call(0, ADDR, 0, 0, 0, 0, n, 0) == 0xffffffff);
    strcpy(s, "192.168");
    CHECK(call(0, NETWORK, 0, 0, 0, 0, n, 0) == 0xc0a8);
    h = call(0, NTOA, 0x0a000102, 0, 0, 0, 0, 0);
    CHECK(!strcmp((char *)mem + h, "10.0.1.2"));
    CHECK(call(0, NETOF, 0xc0a80114, 0, 0, 0, 0, 0) == 0xc0a801);
    CHECK(call(0, LNAOF, 0xc0a80114, 0, 0, 0, 0, 0) == 0x14);
    CHECK(call(0, MAKEADDR, 0xc0a801, 0x14, 0, 0, 0, 0) == 0xc0a80114);

    strcpy(s, "example.test");
    start(0, HOSTBYNAME, 0, 0, 0, 0, n, 0, 0, 0);
    CHECK(t[0].waiting);
    h = finish(0);
    CHECK(h && g32(g32(g32(h + 16))) == 0x0a000001);
    strcpy(s, "nosuch.test");
    p32(t[0].data + 0x100, 0x80000000u | 25 << 1 | 1);
    p32(t[0].data + 0x104, t[0].data + 0x120);
    p32(t[0].data + 0x108, 0);
    CHECK(call(0, TAGLIST, 0, 0, 0, 0, t[0].data + 0x100, 0) == 0);
    CHECK(call(0, HOSTBYNAME, 0, 0, 0, 0, n, 0) == 0 && g32(t[0].data + 0x120) == 1);
    strcpy(s, "never.test");
    start(0, HOSTBYNAME, 0, 0, 0, 0, n, 0, 0, 0);
    for (int i = 0; i < 100; i++) {
        tick();
        step(0);
    }
    CHECK(!t[0].done);
    t[0].sig |= CTRL_C;
    CHECK(finish(0) == 0 && ERR(0) == 4);
    t[0].sig = 0;

    strcpy(s, "telnet");
    strcpy(s + 32, "tcp");
    h = call(0, SERVBYNAME, 0, 0, 0, 0, n, n + 32);
    CHECK(h && g32(h + 8) == 23 && !strcmp((char *)mem + g32(h + 12), "tcp"));
    h = call(0, SERVBYPORT, 80, 0, 0, 0, 0, 0);
    CHECK(h && !strcmp((char *)mem + g32(h), "http"));
    strcpy(s, "udp");
    h = call(0, PROTOBYNAME, 0, 0, 0, 0, n, 0);
    CHECK(h && g32(h + 8) == 17);
    CHECK(call(0, HOSTNAME, 64, 0, 0, 0, n, 0) == 0 && !strcmp(s, "a1200"));
    CHECK(call(0, HOSTID, 0, 0, 0, 0, 0, 0) == 0x0a000002);
}

static void test_udp(void)
{
    reset();
    int r = (int)call(0, SOCKET, 2, 2, 0, 0, 0, 0), s = (int)call(1, SOCKET, 2, 2, 17, 0, 0, 0);
    address(t[0].data, 0, 5000);
    CHECK(call(0, BIND, r, 16, 0, 0, t[0].data, 0) == 0);
    address(t[1].data, 0x7f000001, 5000);
    strcpy((char *)mem + t[1].data + 0x100, "datagram");
    start(1, SENDTO, s, 8, 0, 16, t[1].data + 0x100, t[1].data, 0, 0);
    CHECK(finish(1) == 8);
    p32(t[0].data + 32, 16);
    start(0, RECVFROM, r, 100, 0, 0, t[0].data + 0x200, t[0].data + 16, t[0].data + 32, 0);
    CHECK(finish(0) == 8 && !memcmp(GOT(0), "datagram", 8) && g32(t[0].data + 20) == 0x7f000001);
    CHECK((int)call(0, SOCKET, 2, 3, 1, 0, 0, 0) == -1);
    CHECK((int)call(0, SOCKET, 17, 1, 0, 0, 0, 0) == -1 && ERR(0) == 47);
}

/* calls with anything in them: nothing may be read or written outside the Amiga's memory */
static void test_noise(uint32_t rounds)
{
    reset();
    srand(1);
    for (uint32_t r = 0; r < rounds; r++) {
        int i = rand() % TASKS;
        uint32_t a[8];
        for (int n = 0; n < 8; n++)
            switch (rand() % 5) {
            case 0: a[n] = (uint32_t)rand() % 8; break;
            case 1: a[n] = 0x40000 + (uint32_t)rand() % 0x1000; break;
            case 2: a[n] = TOP - (uint32_t)rand() % 20; break;
            case 3: a[n] = (uint32_t)rand() << 16 ^ (uint32_t)rand(); break;
            default: a[n] = 0xffffffffu - (uint32_t)rand() % 4;
            }
        if (a[4] >= 0xf80000 && a[4] < 0x1000000)
            a[4] = 0;
        for (int n = 0; n < 64; n++)
            mem[0x40000 + rand() % 0x1000] = (uint8_t)(rand() % 3 ? 0 : rand());
        if (rand() % 500 == 0)
            open_task(i);
        start(i, rand() % 48, a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7]);
        for (int n = 0; n < 3 && !t[i].done; n++) {
            if (rand() % 3 == 0)
                t[i].sig |= CTRL_C;
            tick();
            step(i);
        }
        t[i].sig = 0;
        if (rand() % 4 == 0)
            tick();
    }
    h6_bsd_write(BOARD + 0x4000, TOP - 4, 4);
    h6_bsd_write(BOARD + 0x4000, 0xffffff00u, 4);
}

int main(int argc, char **argv)
{
    mem = calloc(1, 0x1000000);
    ASAN_POISON_MEMORY_REGION(mem + TOP, 0x1000000 - TOP);
    h6_bsd_memory((uintptr_t)mem, TOP, 0, 0);

    test_basics();
    test_big();
    test_connect();
    test_select();
    test_passing();
    test_events();
    test_names();
    test_udp();
    test_noise(argc > 1 ? (uint32_t)atoi(argv[1]) : 300000);

    printf("%d checks, %d failed\n", checks, failures);
    return failures != 0;
}
