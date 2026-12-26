/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * The bsdsocket.library test that runs on the (emulated) Amiga, without AmigaDOS: a small telnet-like server that hands
 * each caller to a task of its own, as telnetd does, and six callers from this machine. Over the pretend network of
 * ../net_fake.c. It reports on Emu68's debug port, which comes out of the serial port.
 */
#include <exec/types.h>
#include <exec/execbase.h>
#include <exec/memory.h>
#include <exec/tasks.h>
#include <sys/socket.h>
#include <sys/filio.h>
#include <sys/errno.h>
#include <netinet/in.h>
#include <netdb.h>
#include <libraries/bsdsocket.h>

#define __NOLIBBASE__
#define EXEC_BASE_NAME SysBase
#include <inline/exec.h>
#define BSDSOCKET_BASE_NAME sb
#include <inline/bsdsocket.h>

#define CTRL_C      0x1000
#define CALLERS     6

struct ExecBase *SysBase;
static int checks, failures;

static void say(const char *s)
{
    while (*s)
        *(volatile UBYTE *)0xdeadbeef = *s++;
}

static void number(LONG v)
{
    static const ULONG ten[] = { 1000000000, 100000000, 10000000, 1000000, 100000, 10000, 1000, 100, 10, 1 };
    ULONG u = v < 0 ? -v : v;
    char b[16];
    int n = 0;
    if (v < 0)
        b[n++] = '-';
    for (int i = 0; i < 10; i++) {
        char d = '0';
        for (; u >= ten[i]; u -= ten[i])
            d++;
        if (d != '0' || i == 9 || (n && b[n - 1] != '-'))
            b[n++] = d;
    }
    b[n] = 0;
    say(b);
}

static void check(int ok, int line, const char *what)
{
    checks++;
    if (!ok) {
        failures++;
        say("AMIGA FAIL line ");
        number(line);
        say(": ");
        say(what);
        say("\n");
    }
}
#define CHECK(x) check((x) != 0, __LINE__, #x)

static void set(void *p, int v, int n) { UBYTE *b = p; while (n--) *b++ = v; }
static int same(const char *a, const char *b) { while (*a && *a == *b) a++, b++; return *a == *b; }
static int length(const char *s) { int n = 0; while (s[n]) n++; return n; }

/* a task of our own, with a stack that is big enough */
static struct Task *spawn(void (*entry)(void), const char *name, APTR data)
{
    ULONG size = 8192;
    struct Task *t = AllocMem(sizeof *t, MEMF_PUBLIC | MEMF_CLEAR);
    UBYTE *stack = AllocMem(size, MEMF_PUBLIC | MEMF_CLEAR);
    t->tc_Node.ln_Type = NT_TASK;
    t->tc_Node.ln_Name = (char *)name;
    t->tc_SPLower = stack;
    t->tc_SPUpper = t->tc_SPReg = stack + size;
    t->tc_UserData = data;
    AddTask(t, (APTR)entry, 0);
    return t;
}

static void address(struct sockaddr_in *a, ULONG ip, int port)
{
    set(a, 0, sizeof *a);
    a->sin_len = sizeof *a;
    a->sin_family = AF_INET;
    a->sin_port = port;
    a->sin_addr.s_addr = ip;
}

/* what a handler task is told, and tells */
struct job {
    struct Task *boss;
    ULONG done_signal;
    LONG id;
    volatile int done;
};

/* one caller, in a task of its own: take the socket over, echo until the caller goes */
static void handler(void)
{
    struct job *job = FindTask(0)->tc_UserData;
    struct Library *sb = OpenLibrary((CONST_STRPTR)"bsdsocket.library", 4);

    CHECK(sb);
    if (sb) {
        LONG err = 0, one = 1;
        SetErrnoPtr(&err, sizeof err);
        LONG s = ObtainSocket(job->id, AF_INET, SOCK_STREAM, 0);
        CHECK(s >= 0);
        CHECK(IoctlSocket(s, FIONBIO, (char *)&one) == 0);
        CHECK(setsockopt(s, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof one) == 0);
        CHECK(send(s, "login:", 6, 0) == 6);
        for (;;) {
            fd_set r;
            char line[64];
            set(&r, 0, sizeof r);
            r.fds_bits[0] = 1 << s;
            if (WaitSelect(s + 1, &r, 0, 0, 0, 0) != 1) {
                CHECK(!"WaitSelect in the handler");
                break;
            }
            LONG n = recv(s, line, sizeof line, 0);
            if (n <= 0) {
                CHECK(n == 0);
                break;
            }
            CHECK(send(s, line, n, 0) == n);
            CHECK(recv(s, line, sizeof line, 0) == -1 && err == EWOULDBLOCK);
        }
        CHECK(CloseSocket(s) == 0);
        CloseLibrary(sb);
    }
    Forbid();
    job->done = 1;
    Signal(job->boss, job->done_signal);
}

static struct job jobs[CALLERS];
static volatile int server_up, server_done;
static struct Task *boss;
static ULONG server_stop;

/* the listener: WaitSelect with a signal to end by, as a door of a BBS would */
static void server(void)
{
    struct Library *sb = OpenLibrary((CONST_STRPTR)"bsdsocket.library", 4);
    BYTE bit = AllocSignal(-1), done = AllocSignal(-1);
    struct sockaddr_in a;
    int calls = 0;

    server_stop = 1 << bit;
    LONG l = socket(AF_INET, SOCK_STREAM, 0);
    CHECK(l == 0);
    address(&a, INADDR_ANY, 23);
    CHECK(bind(l, (struct sockaddr *)&a, sizeof a) == 0);
    CHECK(listen(l, 8) == 0);
    server_up = 1;
    for (;;) {
        fd_set r;
        ULONG sigs = server_stop | 1 << done;
        set(&r, 0, sizeof r);
        r.fds_bits[0] = 1 << l;
        LONG n = WaitSelect(l + 1, &r, 0, 0, 0, &sigs);
        CHECK(n >= 0);
        if (n > 0 && calls < CALLERS) {
            struct sockaddr_in from;
            socklen_t len = sizeof from;
            LONG s = accept(l, (struct sockaddr *)&from, &len);
            CHECK(s >= 0 && from.sin_addr.s_addr == 0x7f000001);
            struct job *j = &jobs[calls++];
            j->boss = FindTask(0);
            j->done_signal = 1 << done;
            j->id = ReleaseSocket(s, UNIQUE_ID);
            CHECK(j->id >= 0);
            spawn(handler, "caller", j);
        }
        if (sigs & server_stop)
            break;
    }
    for (;;) {                                  /* every handler gone */
        int left = 0;
        for (int i = 0; i < calls; i++)
            left += !jobs[i].done;
        if (!left)
            break;
        Wait(1 << done);
    }
    CHECK(calls == CALLERS);
    CHECK(CloseSocket(l) == 0);
    CloseLibrary(sb);
    Forbid();
    server_done = 1;
    Signal(boss, CTRL_C << 1);                  /* SIGBREAKF_CTRL_D */
}

static void breaker(void)
{
    struct job *j = FindTask(0)->tc_UserData;
    struct Library *sb = OpenLibrary((CONST_STRPTR)"bsdsocket.library", 4);
    struct timeval wait;
    set(&wait, 0, sizeof wait);
    wait.tv_usec = 200000;
    WaitSelect(0, 0, 0, 0, &wait, 0);
    Signal(j->boss, CTRL_C);
    CloseLibrary(sb);
}

static void the_test(void)
{
    struct Library *sb = OpenLibrary((CONST_STRPTR)"bsdsocket.library", 4);
    say("AMIGA test starts\n");
    CHECK(sb);
    if (!sb)
        goto out;
    CHECK(sb->lib_Version == 4);
    CHECK(getdtablesize() == 64);
    boss = FindTask(0);
    spawn(server, "server", 0);

    struct timeval tenth;
    set(&tenth, 0, sizeof tenth);
    tenth.tv_usec = 100000;
    while (!server_up)
        CHECK(WaitSelect(0, 0, 0, 0, &tenth, 0) == 0);
    say("AMIGA server is up\n");

    LONG c[CALLERS];
    struct sockaddr_in a;
    for (int i = 0; i < CALLERS; i++) {
        c[i] = socket(AF_INET, SOCK_STREAM, 0);
        address(&a, 0x7f000001, 23);
        CHECK(connect(c[i], (struct sockaddr *)&a, sizeof a) == 0);
        char b[16] = { 0 };
        CHECK(recv(c[i], b, 6, MSG_WAITALL) == 6 && same(b, "login:"));
    }
    say("AMIGA six callers are in\n");
    for (int round = 0; round < 3; round++)
        for (int i = CALLERS - 1; i >= 0; i--) {
            char text[8] = { 'c', 'a', 'l', 'l', '0' + i, '0' + round, 0 }, b[8] = { 0 };
            CHECK(send(c[i], text, 6, 0) == 6);
            CHECK(recv(c[i], b, 6, MSG_WAITALL) == 6 && same(b, text));
        }
    say("AMIGA echoes done\n");

    /* Ctrl-C from another task ends a recv that waits; the signal stays */
    static struct job j;
    j.boss = FindTask(0);
    spawn(breaker, "breaker", &j);
    char b[8];
    CHECK(recv(c[0], b, 6, 0) == -1 && Errno() == EINTR);
    CHECK(SetSignal(0, CTRL_C) & CTRL_C);

    /* events */
    BYTE bit = AllocSignal(-1);
    struct TagItem tags[] = { { SBTM_SETVAL(SBTC_SIGEVENTMASK), 1 << bit }, { TAG_DONE, 0 } };
    CHECK(SocketBaseTagList(tags) == 0);
    LONG mask = FD_READ;
    CHECK(setsockopt(c[1], SOL_SOCKET, SO_EVENTMASK, &mask, sizeof mask) == 0);
    CHECK(send(c[1], "ev", 2, 0) == 2);
    CHECK(Wait(1 << bit));
    ULONG events = 0;
    CHECK(GetSocketEvents(&events) == c[1] && events == FD_READ);
    say("AMIGA events done\n");

    /* names */
    struct hostent *h = gethostbyname("example.test");
    CHECK(h && *(ULONG *)h->h_addr_list[0] == 0x0a000001);
    CHECK(!gethostbyname("nosuch.test"));
    struct in_addr in = { 0xc0a80105 };
    CHECK(same(Inet_NtoA(in.s_addr), "192.168.1.5"));
    CHECK(inet_addr("192.168.1.5") == 0xc0a80105);
    char host[32];
    CHECK(gethostname(host, sizeof host) == 0 && length(host) == 5);

    for (int i = 0; i < CALLERS; i++)
        CHECK(CloseSocket(c[i]) == 0);
    ULONG sigs = 0;
    while (!server_done) {
        /* the server ends when told */
        Signal((struct Task *)jobs[0].boss, server_stop);
        sigs = Wait(CTRL_C << 1);
        CHECK(sigs);
    }
    say("AMIGA server is down\n");

    /* opening and closing again and again takes no memory */
    CloseLibrary(sb);
    ULONG before = AvailMem(MEMF_ANY);
    for (int i = 0; i < 100; i++) {
        sb = OpenLibrary((CONST_STRPTR)"bsdsocket.library", 4);
        if (!sb)
            break;
        LONG s = socket(AF_INET, SOCK_STREAM, 0);
        CHECK(s == 0);
        CloseLibrary(sb);
    }
    CHECK(sb);
    CHECK(AvailMem(MEMF_ANY) == before);
out:
    say("AMIGA ");
    number(checks);
    say(" checks, ");
    number(failures);
    say(" failed\n");
}

static void task(void)
{
    the_test();
    Wait(0);
}

void amiga_main(void)
{
    register struct ExecBase *a6 __asm("a6");
    SysBase = a6;
    spawn(task, "bsdtest", 0);
    Wait(0);
}
