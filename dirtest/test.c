/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * Test h6/dosdir_h6.c on a PC. The Amiga is faked: its memory is a block here, and the part of the handler in
 * h6/dosdir/dosdir.s that asks the host is played by send(). The FAT32 and exFAT images are those of sharetest/test.c,
 * which is taken in whole for its builder. Scripted packets first, then random ones. Run by run.sh.
 */

#define main sharetest_main
#define raw image_raw          /* reads here are given what waits in queue_h6.c, as the stick driver does */
#include "../sharetest/test.c"
#undef main

#include "dosdir_h6.h"
#include "../h6/dosdir_rom.h"
#include "teststore.h"
#include "queue_h6.h"
#undef raw

static int raw(uint32_t lba, uint32_t count, void *data)
{
    int r = image_raw(lba, count, data);
    if (!r)
        h6_queue_over(lba, count, data);
    return r;
}

static uint32_t queued_writes, most_writes;
static int failing;                     /* the stick takes no more */

static int queued_write(uint32_t lba, uint32_t count, void *data)
{
    if (failing)
        return -1;
    queued_writes++;
    memcpy(image + (size_t)lba * 512, data, (size_t)count * 512);
    return 0;
}

static int queued_flush(void)
{
    return 0;
}

#define RAM_TOP     0xa00000u
#define BOARD       0x00ea0000u
#define REG         (BOARD + 0x4000)

/* where the fake Amiga keeps things */
#define RQ          0x1000u
#define PKT         0x1100u
#define VOL         0x1200u
#define NODE        0x1300u
#define PORT        0x1400u
#define FIB         0x1500u
#define INFO        0x1700u
#define HANDLE      0x1800u
#define NAME        0x2000u
#define LOCKS       0x3000u         /* spare FileLocks, 32 bytes apart, never used twice until it wraps */
#define BUFFER      0x200000u

static uint8_t *ram;
static uint32_t fourth;
static uint32_t spare, next_spare = LOCKS, res2, freed, pieces;

static uint32_t peek(uint32_t a)
{
    return (uint32_t)ram[a] << 24 | ram[a + 1] << 16 | ram[a + 2] << 8 | ram[a + 3];
}

static void poke(uint32_t a, uint32_t x)
{
    ram[a] = (uint8_t)(x >> 24);
    ram[a + 1] = (uint8_t)(x >> 16);
    ram[a + 2] = (uint8_t)(x >> 8);
    ram[a + 3] = (uint8_t)x;
}

static void new_spare(void)
{
    spare = next_spare;
    next_spare += 32;
    if (next_spare >= LOCKS + 32 * 2000)
        next_spare = LOCKS;
}

/* one packet, as serve does it: res1, and res2 in res2 */
static uint32_t send(uint32_t type, uint32_t a1, uint32_t a2, uint32_t a3)
{
    poke(PKT + 8, type);
    poke(PKT + 12, 0x5a5a5a5a);
    poke(PKT + 16, 0x5a5a5a5a);
    poke(PKT + 20, a1);
    poke(PKT + 24, a2);
    poke(PKT + 28, a3);
    poke(PKT + 32, fourth);
    poke(RQ + 0, PKT);
    pieces = 0;
    freed = 0;
    for (;;) {
        poke(RQ + 4, spare);
        uint32_t before = queued_writes;
        h6_dosdir_write(REG, RQ, 4);
        if (queued_writes - before > most_writes)
            most_writes = queued_writes - before;
        uint32_t flags = peek(RQ + 16);
        pieces++;
        if (flags & 1)
            new_spare();
        if (flags & 2)
            freed = peek(RQ + 20);
        if (!(flags & 4))
            break;
        if (pieces > 100000) {
            CHECK(!"a packet never ends");
            break;
        }
    }
    res2 = peek(PKT + 16);
    return peek(PKT + 12);
}

static uint32_t bstr_at(const char *s)
{
    size_t n = strlen(s);
    ram[NAME] = (uint8_t)n;
    memcpy(ram + NAME + 1, s, n);
    return NAME >> 2;
}

static uint32_t locate(uint32_t lock, const char *name)
{
    return send(8, lock, bstr_at(name), (uint32_t)-2);
}

static uint32_t open_in(uint32_t lock, const char *name)
{
    if (!send(1005, HANDLE >> 2, lock, bstr_at(name)))
        return 0;
    return peek(HANDLE + 36);
}

static int fib_named(const char *name)
{
    return ram[FIB + 8] == strlen(name) && !memcmp(ram + FIB + 9, name, strlen(name));
}

static void start(int exfat)
{
    build(exfat, 0, 2);
    memset(ram, 0, RAM_TOP);
    next_spare = LOCKS;
    new_spare();
    CHECK(h6_dosdir_init(raw) == 1);
    h6_dosdir_placed(BOARD);
    poke(RQ + 8, VOL);
    poke(RQ + 12, PORT);
}

static void startup_ok(void)
{
    CHECK(send(0, 0, 0, NODE >> 2) == 0xffffffffu && res2 == 0);
}

static int count_listing(uint32_t lock)
{
    int n = 0;
    CHECK(send(23, lock, FIB >> 2, 0));
    while (send(24, lock, FIB >> 2, 0) && n < 1000)
        n++;
    CHECK(res2 == 232);
    return n;
}

static int data_is(int k, uint32_t at, uint32_t n, uint32_t upto)
{
    for (uint32_t i = 0; i < n; i++)
        if (ram[BUFFER + i] != (at + i < upto ? pattern(k, at + i) : 0))
            return 0;
    return 1;
}

static int rename_to(const char *from, const char *to);
static int set_on(uint32_t type, const char *name, uint32_t value);

static void scripted(int exfat)
{
    start(exfat);
    CHECK(send(1027, 0, 0, 0) == 0 && res2 == 218);             /* nothing before the startup packet */
    startup_ok();
    CHECK(peek(VOL + 4) == 2 && peek(VOL + 8) == PORT && peek(VOL + 40) == (VOL + 44) >> 2);
    CHECK(ram[VOL + 44] == 6 && !memcmp(ram + VOL + 45, "Shared", 6));
    CHECK(peek(NODE + 8) == PORT);
    CHECK(send(1027, 0, 0, 0) == 0xffffffffu);

    /* the root */
    CHECK(send(23, 0, FIB >> 2, 0) && peek(FIB + 4) == 1 && fib_named("Shared"));
    CHECK(count_listing(0) == 8);
    uint32_t root = locate(0, "SH0:");
    CHECK(root && peek((root << 2) + 16) == VOL >> 2 && peek((root << 2) + 12) == PORT);
    CHECK(count_listing(root) == 8);
    CHECK(send(29, root, 0, 0) == 0 && res2 == 0);

    /* names */
    uint32_t big = locate(0, "Shared:BIG FILE.bin");
    CHECK(big && send(23, big, FIB >> 2, 0) && fib_named("Big File.BIN"));
    CHECK(peek(FIB + 4) == (uint32_t)-3 && peek(FIB + 124) == BIG && peek(FIB + 128) == (BIG + 511) / 512);
    CHECK(peek(FIB + 132) == 46 * 365 + 11 + 60 && peek(FIB + 136) == 13 * 60 + 45 && peek(FIB + 140) == 1500);
    CHECK(send(24, big, FIB >> 2, 0) == 0 && res2 == 212);
    uint32_t sub = locate(root, "sub");
    CHECK(sub && count_listing(sub) == 1);
    uint32_t inner = locate(sub, "inner");
    CHECK(inner);
    CHECK(locate(sub, "") && locate(sub, "/sub/inner") && locate(sub, "/Sub/") && locate(sub, ":sub"));
    /* an assign (C:, LIBS:) comes as its lock and the whole name; ":" alone is from the root */
    CHECK(locate(sub, "C:inner") && locate(sub, "C:") && !locate(sub, "C:sub") && res2 == 205 && locate(0, "SH0:sub/inner"));
    CHECK(locate(sub, "//") == 0 && res2 == 205);
    CHECK(locate(sub, "nothing") == 0 && res2 == 205);
    CHECK(locate(sub, "..") == 0 && res2 == 205);
    CHECK(locate(inner, "x") == 0 && res2 == 212);
    CHECK(locate(0, made.longest) == 0);
    CHECK(locate(0x12345, "x") == 0 && res2 == 211);

    /* parents */
    uint32_t p = send(29, inner, 0, 0);
    CHECK(p && send(23, p, FIB >> 2, 0) && fib_named("Sub"));
    CHECK(send(40, p, sub, 0) && !send(40, p, root, 0));
    uint32_t pp = send(29, p, 0, 0);
    CHECK(pp && send(23, pp, FIB >> 2, 0) && fib_named("Shared") && send(40, pp, 0, 0));
    uint32_t d = send(19, sub, 0, 0);
    CHECK(d && d != sub && send(40, d, sub, 0));

    /* a freed lock is gone */
    CHECK(send(15, d, 0, 0) && freed == d << 2);
    CHECK(send(15, d, 0, 0) == 0 && res2 == 211 && !freed);
    CHECK(send(15, 0, 0, 0) && !freed);

    /* info */
    CHECK(send(26, 0, INFO >> 2, 0) && peek(INFO + 8) == 80 && peek(INFO + 28) == VOL >> 2);
    CHECK(send(25, INFO >> 2, 0, 0) && peek(INFO + 12) == peek(INFO + 16));
    CHECK(send(7, 0, 0, 0) == VOL >> 2);

    /* reading, in pieces */
    uint32_t f = open_in(0, "split.dat");
    CHECK(f);
    CHECK(send('R', f, BUFFER, 100000) == SPLIT && data_is(2, 0, SPLIT, SPLIT));
    CHECK(pieces == (SPLIT + CHUNK - 1) / CHUNK);
    CHECK(send('R', f, BUFFER, 10) == 0 && res2 == 0);
    CHECK(send(1008, f, 100, (uint32_t)-1) == SPLIT);
    CHECK(send('R', f, BUFFER, 50) == 50 && data_is(2, 100, 50, SPLIT));
    CHECK(send(1008, f, 0, 0) == 150);
    CHECK(send(1008, f, (uint32_t)-4, 1) == 150);
    CHECK(send('R', f, BUFFER, 0x7fffffff) == 4 && data_is(2, SPLIT - 4, 4, SPLIT));
    CHECK(send(1008, f, 1, 1) == 0xffffffffu && res2 == 219);
    CHECK(send(1008, f, (uint32_t)-1, (uint32_t)-1) == 0xffffffffu && res2 == 219);
    CHECK(send(1008, f, 0, (uint32_t)-1) == SPLIT);
    CHECK(send('R', f, RAM_TOP - 10, 100) == 0xffffffffu && res2 == 219);   /* a buffer that does not fit */
    CHECK(send('R', f, 0, 100) == 0xffffffffu);
    CHECK(send('R', f, BUFFER, (uint32_t)-1) == 0xffffffffu);
    CHECK(send(1034, f, FIB >> 2, 0) && fib_named("split.dat"));
    uint32_t dl = send(1030, f, 0, 0), dp = send(1031, f, 0, 0);
    CHECK(dl && dp && send(40, dp, 0, 0));
    fail_after = 1;
    reads = 0;
    CHECK(send('R', f, BUFFER, 20000) == 0xffffffffu && res2);
    fail_after = 0;
    CHECK(send(1007, f, 0, 0) && send(1007, f, 0, 0) == 0 && res2 == 211);
    CHECK(send('R', f, BUFFER, 1) == 0xffffffffu && res2 == 211);
    CHECK(open_in(0, "sub") == 0 && res2 == 212);
    CHECK(open_in(0, "nothing") == 0 && res2 == 205);
    f = open_in(sub, "inner");
    CHECK(f && send('R', f, BUFFER, 2000) == 1000 && data_is(8, 0, 1000, 1000) && send(1007, f, 0, 0));
    f = open_in(0, "empty");
    CHECK(f && send('R', f, BUFFER, 10) == 0 && send(1007, f, 0, 0));

    /* a lock made into an open file */
    uint32_t l = locate(sub, "inner");
    CHECK(send(1026, HANDLE >> 2, l, 0) && freed == l << 2);
    f = peek(HANDLE + 36);
    CHECK(send('R', f, BUFFER, 10) == 10 && data_is(8, 0, 10, 10));
    CHECK(send(23, l, FIB >> 2, 0) == 0 && res2 == 211);
    CHECK(send(1026, HANDLE >> 2, sub, 0) == 0 && res2 == 212);

    /* nothing can be written */
    static const uint32_t writes[] = { 9, 16, 17, 21, 22, 28, 34, 1004, 1006, 1021, 1036 };
    for (unsigned i = 0; i < sizeof writes / sizeof *writes; i++)
        CHECK(send(writes[i], 0, 0, 0) == 0 && res2 == 214);
    CHECK(send('W', f, BUFFER, 10) == 0xffffffffu && res2 == 214);
    CHECK(send(1022, f, 0, 0) == 0xffffffffu && res2 == 214);
    CHECK(send(1033, 0, 0, 0) == 0 && res2 == 209);             /* ExAll: DOS then lists by ExNext */
    CHECK(send(12345, 0, 0, 0) == 0 && res2 == 209);
    CHECK(send(5, 0, 0, 0) == 0 && res2 == 202);

    /* two listings of one directory at once, by their FIBs */
    uint32_t many = locate(0, "many");
    CHECK(send(23, many, FIB >> 2, 0) && send(23, many, INFO >> 2, 0));
    for (int i = 0; i < MANY; i++) {
        char name[64];
        snprintf(name, sizeof name, "A rather long file name, number %d", i);
        CHECK(send(24, many, FIB >> 2, 0) && fib_named(name));
        CHECK(send(24, many, INFO >> 2, 0) && ram[INFO + 8] == strlen(name));
    }
    CHECK(send(24, many, FIB >> 2, 0) == 0 && res2 == 232);
    CHECK(send(24, many, FIB >> 2, 0) == 0 && res2 == 232);
    poke(FIB, 0xfffffff0);
    CHECK(send(24, many, FIB >> 2, 0) == 0 && res2 == 232);

    /* no spare, then no room for more locks */
    uint32_t keep = spare;
    spare = 0;
    CHECK(locate(0, "") == 0 && res2 == 103);
    spare = keep;
    int made_locks = 0;
    while (locate(0, "") && made_locks < 1000)
        made_locks++;
    CHECK(res2 == 103 && made_locks > 100 && made_locks < 400);

    /* a reset forgets everything, the board too */
    h6_dosdir_reset();
    CHECK(h6_dosdir_present() && !h6_dosdir_address(REG));
    h6_dosdir_placed(BOARD);
    CHECK(send(23, root, FIB >> 2, 0) == 0 && res2 == 218);
    startup_ok();
    CHECK(send(23, root, FIB >> 2, 0) == 0 && res2 == 211);
}

/* packets whose arguments send() has no room for */
static uint32_t send4(uint32_t type, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4)
{
    fourth = a4;
    uint32_t r = send(type, a1, a2, a3);
    fourth = 0;
    return r;
}

static uint32_t bstr2(const char *s);

static int rename_to(const char *from, const char *to)
{
    uint32_t a = bstr_at(from), b = bstr2(to);
    return send4(17, 0, a, 0, b) != 0;
}

static int set_on(uint32_t type, const char *name, uint32_t value)
{
    return send4(type, 0, 0, bstr_at(name), value) != 0;
}

/* ---- writing, with the test's own writer (FAT32) ---- */

static int rw(uint32_t lba, uint32_t count, void *data, int write)
{
    if (!write)
        return raw(lba, count, data);
    if ((uint64_t)lba + count > SECTORS)
        return -1;
    if (h6_queue_held()) {
        if (!h6_queue_add(lba, count, data))
            return 0;
        CHECK(!h6_queue_drain());
        if (!h6_queue_add(lba, count, data))
            return 0;
    }
    CHECK(!h6_queue_drain());
    memcpy(image + (size_t)lba * 512, data, (size_t)count * 512);
    return 0;
}

static uint32_t bstr2(const char *s)
{
    size_t n = strlen(s);
    ram[NAME + 0x200] = (uint8_t)n;
    memcpy(ram + NAME + 0x201, s, n);
    return (NAME + 0x200) >> 2;
}

static void fill(uint32_t n, int k)
{
    for (uint32_t i = 0; i < n; i++)
        ram[BUFFER + i] = pattern(k, i);
}

static uint32_t wr_open(uint32_t type, const char *name)
{
    return send(type, HANDLE >> 2, 0, bstr_at(name)) ? peek(HANDLE + 36) : 0;
}

/* the file holds pattern k for n bytes */
static int holds_pattern(const char *name, int k, uint32_t n)
{
    uint32_t f = wr_open(1005, name);
    memset(ram + BUFFER, 0x55, n + 1);
    int ok = f && send('R', f, BUFFER, n + 1) == n && data_is(k, 0, n, n);
    return send(1007, f, 0, 0) && ok;
}

static int flushes;
static int count_flush(void) { flushes++; return 0; }

static void writing(void)
{
    start(0);
    static h6_store_t counted;
    counted = *teststore(rw);
    counted.flush = count_flush;
    h6_dosdir_store(&counted);
    startup_ok();
    /* a change is stored after a quiet second, not at once */
    uint32_t made_lock = send(22, 0, bstr_at("Later"), 0);
    CHECK(made_lock && !flushes);
    h6_dosdir_poll(100);
    h6_dosdir_poll(1099);
    CHECK(!flushes);
    h6_dosdir_poll(1100);
    CHECK(flushes == 1);
    h6_dosdir_poll(5000);
    /* writes are done one for each time the handler asks, and a stick that fails one is the packet's error */
    uint32_t done = queued_writes;
    CHECK(send(22, 0, bstr_at("Queued"), 0) && pieces > 2 && queued_writes > done && most_writes == 1);
    CHECK(!h6_queue_pending());
    failing = 1;
    CHECK(send(22, 0, bstr_at("Lost"), 0) == 0 && res2 == 213);
    failing = 0;
    CHECK(!h6_queue_pending());
    CHECK(flushes == 1);
    send(15, made_lock, 0, 0);
    /* and in the middle of a long copy, every five seconds */
    for (uint32_t t = 10000; t <= 15000; t += 500) {
        CHECK(send(16, 0, bstr_at("Later"), 0));
        uint32_t again = send(22, 0, bstr_at("Later"), 0);
        CHECK(again);
        send(15, again, 0, 0);
        h6_dosdir_poll(t);
    }
    CHECK(flushes == 2);
    CHECK(send(27, 0, 0, 0) && flushes == 2);                  /* AmigaDOS's flush: nothing new to store */
    CHECK(send(16, 0, bstr_at("Later"), 0));
    CHECK(send(27, 0, 0, 0) && flushes == 3);                  /* and at once when there is */
    CHECK(send(25, INFO >> 2, 0, 0) && peek(INFO + 8) == 82 && peek(INFO + 16) < peek(INFO + 12));

    /* a new file, written in pieces, and read back */
    uint32_t f = wr_open(1006, "new file.txt");
    CHECK(f);
    CHECK(!wr_open(1005, "new file.txt") && res2 == 202);      /* exclusive */
    CHECK(!send(16, 0, bstr_at("new file.txt"), 0) && res2 == 202);
    fill(70000, 9);
    CHECK(send('W', f, BUFFER, 70000) == 70000 && pieces >= (70000 + CHUNK - 1) / CHUNK);
    CHECK(send(1008, f, 100, (uint32_t)-1) == 70000);
    CHECK(send('W', f, BUFFER + 100, 50) == 50);
    CHECK(send('W', f, RAM_TOP - 4, 50) == 0xffffffffu && res2);
    CHECK(send(1007, f, 0, 0));
    CHECK(holds_pattern("new file.txt", 9, 70000));

    /* NEWFILE empties, keeping the name's case; READWRITE does not */
    f = wr_open(1006, "NEW FILE.TXT");
    CHECK(f && send('R', f, BUFFER, 10) == 0);
    fill(10, 3);
    CHECK(send('W', f, BUFFER, 10) == 10 && send(1007, f, 0, 0));
    f = wr_open(1004, "new file.txt");
    CHECK(f && send(1008, f, 0, 1) == 0);
    for (int i = 0; i < 10; i++)
        ram[BUFFER + i] = pattern(3, 10 + i);
    CHECK(send('W', f, BUFFER, 10) == 10);
    /* set size: longer is zeros, shorter cuts */
    CHECK(send(1022, f, 3000, (uint32_t)-1) == 3000);
    CHECK(send(1008, f, 20, (uint32_t)-1) == 20 && send('R', f, BUFFER, 4000) == 2980);
    CHECK(!ram[BUFFER] && !ram[BUFFER + 2979]);
    CHECK(send(1022, f, 20, (uint32_t)-1) == 20);
    CHECK(send(1008, f, 0, 0) == 20 && send(1007, f, 0, 0));
    CHECK(holds_pattern("new file.txt", 3, 20));

    /* folders */
    uint32_t d = send(22, 0, bstr_at("Drawer"), 0);
    CHECK(d);
    CHECK(!send(22, 0, bstr_at("drawer"), 0) && res2 == 203);
    f = send(1006, HANDLE >> 2, d, bstr_at("inside")) ? peek(HANDLE + 36) : 0;
    fill(2000, 4);
    CHECK(f && send('W', f, BUFFER, 2000) == 2000 && send(1007, f, 0, 0));
    CHECK(count_listing(d) == 1);
    CHECK(send(15, d, 0, 0));
    CHECK(!send(16, 0, bstr_at("Drawer"), 0) && res2 == 216);
    CHECK(!send(22, 0, bstr_at("no/such"), 0) && res2 == 205);
    CHECK(!send(22, 0, bstr_at("bad*name"), 0) && res2 == 210);
    CHECK(!wr_open(1006, "trailing.") && res2 == 210);

    /* rename and move, with a lock following */
    d = locate(0, "Drawer/inside");
    CHECK(d);
    CHECK(rename_to("Drawer", "Box"));
    CHECK(send(23, d, FIB >> 2, 0) && fib_named("inside"));
    CHECK(holds_pattern("Box/inside", 4, 2000));
    CHECK(!rename_to("Box", "Box/deeper") && res2 == 202);
    CHECK(!rename_to("Box", "split.dat") && res2 == 203);
    CHECK(rename_to("Box/inside", "Out") && holds_pattern("Out", 4, 2000));
    CHECK(rename_to("Out", "OUT") && send(23, d, FIB >> 2, 0) && fib_named("OUT"));
    CHECK(!send(16, 0, bstr_at("out"), 0) && res2 == 202);      /* still locked */
    CHECK(send(15, d, 0, 0));
    CHECK(send(16, 0, bstr_at("out"), 0) && !locate(0, "out") && res2 == 205);
    CHECK(send(16, 0, bstr_at("Box"), 0));

    /* protect bits */
    CHECK(set_on(21, "new file.txt", 0x05));
    CHECK(!send(16, 0, bstr_at("new file.txt"), 0) && res2 == 222);
    CHECK(!wr_open(1006, "new file.txt") && res2 == 223);
    f = wr_open(1004, "new file.txt");
    CHECK(f && send('W', f, BUFFER, 1) == 0xffffffffu && res2 == 223 && send(1007, f, 0, 0));
    uint32_t l = locate(0, "new file.txt");
    CHECK(send(23, l, FIB >> 2, 0) && peek(FIB + 116) == 0x05 && send(15, l, 0, 0));
    CHECK(set_on(21, "new file.txt", 0x04));                    /* w given back, as "protect w add" */
    l = locate(0, "new file.txt");
    CHECK(send(23, l, FIB >> 2, 0) && !(peek(FIB + 116) & 0x05) && send(15, l, 0, 0));
    CHECK(set_on(21, "new file.txt", 0x01));                    /* d taken away */
    l = locate(0, "new file.txt");
    CHECK(send(23, l, FIB >> 2, 0) && (peek(FIB + 116) & 0x05) == 0x05 && send(15, l, 0, 0));
    CHECK(set_on(21, "new file.txt", 0x00));
    CHECK(set_on(21, "new file.txt", 0x10));
    l = locate(0, "new file.txt");
    CHECK(send(23, l, FIB >> 2, 0) && peek(FIB + 116) == 0x10 && send(15, l, 0, 0));

    /* the other flags and a comment: kept beside the file, where the Amiga does not see it */
    {
        static const char words[] = "my comment";
        int before_listing = count_listing(0);
        ram[NAME + 0x400] = sizeof words - 1;
        memcpy(ram + NAME + 0x401, words, sizeof words - 1);
        f = wr_open(1006, "kept");
        CHECK(f && send(1007, f, 0, 0));
        CHECK(set_on(21, "kept", 0x40));                       /* s */
        CHECK(set_on(28, "kept", (NAME + 0x400) >> 2));
        CHECK(!locate(0, "kept.uaem") && res2 == 205);
        CHECK(count_listing(0) == before_listing + 1);
        l = locate(0, "kept");
        CHECK(send(23, l, FIB >> 2, 0) && peek(FIB + 116) == 0x40 && ram[FIB + 144] == sizeof words - 1 &&
              !memcmp(ram + FIB + 145, words, sizeof words - 1));
        CHECK(send(15, l, 0, 0));
        CHECK(rename_to("kept", "moved"));
        l = locate(0, "moved");
        CHECK(send(23, l, FIB >> 2, 0) && peek(FIB + 116) == 0x40 && ram[FIB + 144] == sizeof words - 1);
        CHECK(send(15, l, 0, 0));
        /* a file made anew over it has neither */
        f = wr_open(1006, "moved");
        CHECK(f && send(1007, f, 0, 0));
        l = locate(0, "moved");
        CHECK(send(23, l, FIB >> 2, 0) && !peek(FIB + 116) && !ram[FIB + 144] && send(15, l, 0, 0));
        CHECK(set_on(21, "moved", 0x20));
        CHECK(send(16, 0, bstr_at("moved"), 0) && count_listing(0) == before_listing);
        CHECK(!wr_open(1006, "a.uaem") && res2 == 210);
    }

    /* date */
    poke(BUFFER, 46 * 365 + 11 + 60);
    poke(BUFFER + 4, 13 * 60 + 45);
    poke(BUFFER + 8, 1500);
    CHECK(set_on(34, "new file.txt", BUFFER));
    l = locate(0, "new file.txt");
    CHECK(send(23, l, FIB >> 2, 0) && peek(FIB + 132) == 46 * 365 + 11 + 60 && peek(FIB + 136) == 13 * 60 + 45 &&
          peek(FIB + 140) == 1500 && send(15, l, 0, 0));
    CHECK(set_on(28, "new file.txt", NAME + 0x400) || res2);

    /* deleting while listing loses no name */
    uint32_t many = locate(0, "many");
    CHECK(send(23, many, FIB >> 2, 0));
    int seen = 0;
    while (send(24, many, FIB >> 2, 0) && seen < 1000) {
        char name[128] = "";
        memcpy(name, ram + FIB + 9, ram[FIB + 8]);
        CHECK(send(16, many, bstr_at(name), 0));
        seen++;
    }
    CHECK(seen == MANY && count_listing(many) == 0);

    /* a folder that has to grow */
    for (int i = 0; i < 40; i++) {
        char name[64];
        snprintf(name, sizeof name, "many/grown file with a long name %d", i);
        f = wr_open(1006, name);
        CHECK(f && send(1007, f, 0, 0));
    }
    CHECK(count_listing(many) == 40);

    /* what the machine is using */
    CHECK(h6_dosdir_keep("BareMetal/Shared/split.dat") == 1);
    CHECK(!send(16, 0, bstr_at("split.dat"), 0) && res2 == 202);
    CHECK(!wr_open(1006, "split.dat") && res2 == 202);
    CHECK(!rename_to("split.dat", "x") && res2 == 202);
    CHECK(h6_dosdir_keep("baremetal/shared/Sub/Inner") == 1);
    CHECK(!rename_to("Sub", "x") && res2 == 202);
    h6_dosdir_keep(0);
    CHECK(rename_to("Sub", "x") && locate(0, "x/inner"));

    /* a full stick */
    f = wr_open(1006, "huge");
    CHECK(f);
    uint32_t got = 0, r;
    fill(0x100000, 1);
    while ((r = send('W', f, BUFFER, 0x100000)) == 0x100000 && got < 1000)
        got++;
    CHECK(r == 0xffffffffu && res2 == 221 && send(1007, f, 0, 0));
    CHECK(send(16, 0, bstr_at("huge"), 0) && holds_pattern("new file.txt", 3, 20));

    h6_dosdir_boot(1, 7);
    CHECK(h6_dosdir_read(BOARD + 0x4004, 1) == 7);
    h6_dosdir_boot(0, 7);
    CHECK(h6_dosdir_read(BOARD + 0x4004, 1) == 0x80);
    h6_dosdir_store(0);
}

static void board(void)
{
    start(0);
    /* the diagnostic area reads back, its size is right, and the segment in it is on a long word */
    for (uint32_t i = 0; i < sizeof dosdir_rom; i++)
        CHECK(h6_dosdir_read(BOARD + 0x100 + i, 1) == dosdir_rom[i]);
    CHECK(h6_dosdir_read(BOARD + 0x100, 4) == 0x90000000u + sizeof dosdir_rom);
    CHECK(h6_dosdir_read(BOARD, 8) == 0 && h6_dosdir_read(BOARD + 0xfffc, 4) == 0);

    /* the register written as two words */
    startup_ok();
    poke(PKT + 8, 1027);
    poke(PKT + 12, 7);
    h6_dosdir_write(REG, RQ >> 16, 2);
    h6_dosdir_write(REG + 2, RQ & 0xffff, 2);
    CHECK(peek(PKT + 12) == 0xffffffffu);

    /* no folder, no board */
    memset(image, 0, (size_t)SECTORS * 512);
    CHECK(h6_dosdir_init(raw) == 0 && !h6_dosdir_present());
    format(1, 0, 1);
    CHECK(h6_dosdir_init(raw) == 0);
    h6_dosdir_placed(BOARD);
    CHECK(send(0, 0, 0, NODE >> 2) == 0 && res2 == 205);
}

/* anything at all: this only has to come back, and the sanitisers to stay quiet */
static uint32_t any_address(void)
{
    static const uint32_t some[] = { 0, 1, 0x3ff, 0x400, RQ, PKT, VOL, NODE, FIB, HANDLE, NAME, BUFFER,
                                     RAM_TOP - 260, RAM_TOP - 24, RAM_TOP - 4, RAM_TOP - 1, RAM_TOP, 0x7fffffff,
                                     0x80000000, 0xfffffff0, 0xffffffff };
    return rnd(3) ? some[rnd(sizeof some / sizeof *some)] : rnd(RAM_TOP + 100);
}

static int rw(uint32_t lba, uint32_t count, void *data, int write);

static void random_packets(int exfat, int rounds, int writable)
{
    static const uint32_t types[] = { 0, 5, 7, 8, 9, 15, 16, 19, 23, 24, 25, 26, 29, 40, 'R', 'W', 1005, 1007, 1008,
                                      1026, 1027, 1028, 1030, 1031, 1034, 99 };
    static const char *const names[] = { "", "/", "//", ":", "sub", "Sub/inner", "/sub", "many", "split.dat",
                                         "big file.bin", "empty", "a?b?c", "x:sub//sub", "..", "nothing" };
    uint32_t known[16] = { 0 }, files[4] = { 0 };     /* locks, and open files */

    int did[2] = { 0, 0 };                      /* reads that gave data, names examined */

    static const uint32_t changes[] = { 16, 17, 21, 22, 28, 34, 'W', 1004, 1006, 1022, 1028 };
    static const char *const made_up[] = { "new", "sub/new", "New", "many/x", "big file.bin/x", "sub", "a.b " };

    start(exfat);
    memcpy(pristine, image, (size_t)SECTORS * 512);
    if (writable)
        h6_dosdir_store(teststore(rw));
    startup_ok();
    for (int i = 0; i < rounds; i++) {
        uint32_t a[3];
        for (int k = 0; k < 3; k++) {
            uint32_t how = rnd(5);
            a[k] = how < 2 ? known[rnd(16)] : how == 2 ? any_address() >> (rnd(2) ? 2 : 0) :
                   how == 3 ? rnd(5) - 2 : FIB >> 2;
        }
        uint32_t type = types[rnd(sizeof types / sizeof *types)];
        fourth = 0;
        if (writable && rnd(2)) {
            type = changes[rnd(sizeof changes / sizeof *changes)];
            uint32_t n = bstr_at(rnd(2) ? names[rnd(sizeof names / sizeof *names)]
                                        : made_up[rnd(sizeof made_up / sizeof *made_up)]);
            uint32_t lock = rnd(2) ? known[rnd(16)] : 0;
            if (type == 16 || type == 22)
                a[0] = lock, a[1] = n;
            else if (type == 17)
                a[0] = lock, a[1] = n, a[2] = 0, fourth = bstr2(made_up[rnd(sizeof made_up / sizeof *made_up)]);
            else if (type == 21 || type == 28 || type == 34)
                a[1] = lock, a[2] = n, fourth = rnd(2) ? rnd(32) : any_address();
            else if (type == 1004 || type == 1006)
                a[0] = HANDLE >> 2, a[1] = lock, a[2] = n;
            else if (type == 'W')
                a[0] = files[rnd(4)], a[1] = rnd(4) ? BUFFER : any_address(),
                a[2] = rnd(8) ? rnd(3000) : rnd(8) ? rnd(70000) : any_address();
            else if (type == 1022)
                a[0] = files[rnd(4)], a[1] = rnd(5000), a[2] = (uint32_t)-1;
        }
        if (type == 8 || type == 1005) {
            uint32_t n = bstr_at(names[rnd(sizeof names / sizeof *names)]);
            if (!rnd(20)) {                                     /* a name of rubbish */
                ram[NAME] = (uint8_t)rnd(256);
                for (int k = 1; k <= 255; k++)
                    ram[NAME + k] = "a/:sub.?"[rnd(9)];
            }
            a[type == 8 ? 1 : 2] = rnd(30) ? n : any_address() >> 2;
            if (type == 8)
                a[0] = rnd(3) ? known[rnd(16)] : 0;
            else
                a[0] = HANDLE >> 2, a[1] = known[rnd(16)];
        }
        /* mostly the kind of thing the packet wants, or little gets past the first check */
        if ((type == 'R' || type == 1007 || type == 1008 || type == 1030 || type == 1031 || type == 1034) && rnd(4))
            a[0] = files[rnd(4)];
        if (type == 'R' && rnd(3))
            a[1] = rnd(2) ? BUFFER : any_address(), a[2] = rnd(2) ? rnd(70000) : any_address();
        if (type == 1008 && rnd(2))
            a[1] = rnd(2000), a[2] = (uint32_t)-1;
        if ((type == 23 || type == 24) && rnd(4))
            a[0] = known[rnd(16)], a[1] = FIB >> 2;
        if (type == 1007 && rnd(3))
            continue;                                           /* or no file stays open */
        uint32_t r = send(type, a[0], a[1], a[2]);
        if (type == 'R' && r && r != 0xffffffffu)
            did[0]++;
        if (type == 24 && r)
            did[1]++;
        if (r && !res2 && (type == 8 || type == 19 || type == 29 || type == 1030))
            known[rnd(16)] = r;
        if ((type == 1005 || type == 1004 || type == 1006) && r)
            files[rnd(4)] = peek(HANDLE + 36);
        if (!rnd(200)) {                                        /* the Amiga scribbles on its own memory */
            for (int k = 0; k < 50; k++)
                ram[LOCKS + rnd(32 * 2000)] = (uint8_t)rnd(256);
        }
        if (!rnd(100)) {                                        /* a request anywhere */
            uint32_t at = any_address();
            if (at >= 0x400 && at <= RAM_TOP - 24 && rnd(2))
                poke(at, rnd(2) ? PKT : any_address());
            h6_dosdir_write(REG, at, 4);
        }
        if (!rnd(2000)) {
            if (rnd(2))
                memcpy(image, pristine, (size_t)SECTORS * 512);     /* a good stick again */
            h6_dosdir_reset();
            h6_dosdir_placed(BOARD);
            poke(RQ + 8, VOL);                                  /* reads may have landed on the request block */
            poke(RQ + 12, PORT);
            uint32_t ok = send(0, 0, 0, NODE >> 2);
            CHECK(ok || !h6_dosdir_present());                  /* a damaged stick may have lost the folder */
        }
        if (!writable && !rnd(5000)) {                          /* a stick that has gone bad */
            for (int k = 0; k < 30; k++)
                image[(v.heap + rnd(v.next * v.per)) * 512 + rnd(512)] = (uint8_t)rnd(256);
        }
    }
    fourth = 0;
    if (writable)
        h6_dosdir_store(0);
    else
        CHECK(did[0] > rounds / 2000 && did[1] > rounds / 2000);
    printf("  %d random reads gave data, %d random names listed\n", did[0], did[1]);
}

static void relabel(int exfat)
{
    static const char longest[] = "123456789012345678901234567890";

    start(exfat);
    startup_ok();
    CHECK(send(9, bstr_at("Other"), 0, 0) == 0 && res2 == 214);     /* read-only */
    start(exfat);
    h6_dosdir_store(teststore(rw));
    startup_ok();
    CHECK(send(9, bstr_at("Work disk"), 0, 0) == 0xffffffffu && res2 == 0);
    CHECK(ram[VOL + 44] == 9 && !memcmp(ram + VOL + 45, "Work disk", 10));
    CHECK(send(23, 0, FIB >> 2, 0) && fib_named("Work disk"));
    CHECK(count_listing(0) == 8);                                  /* the file that keeps it is not listed */
    CHECK(send(9, bstr_at(""), 0, 0) == 0 && send(9, bstr_at("a:b"), 0, 0) == 0 && res2 == 210);
    CHECK(send(9, bstr_at("1234567890123456789012345678901"), 0, 0) == 0 && res2 == 210);
    CHECK(send(9, bstr_at(longest), 0, 0) == 0xffffffffu);
    CHECK(ram[VOL + 44] == 30 && !memcmp(ram + VOL + 45, longest, 31));
    CHECK(send(9, bstr_at("Short"), 0, 0) == 0xffffffffu);
    h6_dosdir_reset();                                             /* the Amiga restarts: the name is read again */
    h6_dosdir_placed(BOARD);
    poke(RQ + 8, VOL);
    poke(RQ + 12, PORT);
    startup_ok();
    CHECK(ram[VOL + 44] == 5 && !memcmp(ram + VOL + 45, "Short", 6));
    h6_dosdir_store(0);
}

/* the volume is the whole stick, all but the app's own folder and trapdoor's settings */
static void whole_stick(void)
{
    h6_dosdir_folder("/");
    start(0);
    CHECK(!share_open(raw) && !teststore(rw)->make_dir("/trapdoor") && !teststore(rw)->make_dir("/trapdoor/config") &&
          !teststore(rw)->make_dir("/trapdoor/other"));
    h6_dosdir_changed();
    h6_dosdir_store(teststore(rw));
    startup_ok();
    CHECK(!locate(0, "BareMetal") && res2 == 205);
    CHECK(!locate(0, "baremetal/shared") && res2 == 205);
    CHECK(!locate(0, "trapdoor/config") && res2 == 205);
    CHECK(!locate(0, "trapdoor/Config/network.txt") && res2 == 205);
    uint32_t beside = locate(0, "trapdoor/other"), above = locate(0, "trapdoor");
    CHECK(beside && send(15, beside, 0, 0));
    CHECK(above);
    int others = above ? count_listing(above) : 0;
    CHECK(others == 1);
    CHECK(above && send(15, above, 0, 0));
    CHECK(!wr_open(1006, "trapdoor/config/network.txt") && res2);
    int seen = count_listing(0);
    CHECK(!wr_open(1006, "baremetal") && res2 == 223);
    CHECK(!send(16, 0, bstr_at("baremetal"), 0) && res2);
    CHECK(!send(22, 0, bstr_at("THEA1200"), 0) && res2 == 223);
    CHECK(!wr_open(1006, "thea1200") && res2 == 223);
    uint32_t made_lock = send(22, 0, bstr_at("Amiga"), 0);
    CHECK(made_lock && send(15, made_lock, 0, 0) && count_listing(0) == seen + 1);
    uint32_t f = wr_open(1006, "Amiga/x.vhd");
    fill(3000, 7);
    CHECK(f && send('W', f, BUFFER, 3000) == 3000);
    CHECK(h6_dosdir_busy("/amiga") && h6_dosdir_busy("/Amiga/X.vhd") && !h6_dosdir_busy("/Amiga/x"));
    CHECK(!h6_dosdir_busy("baremetal"));
    CHECK(send(1007, f, 0, 0) && holds_pattern("Amiga/x.vhd", 7, 3000));
    CHECK(h6_dosdir_keep("/amiga/X.vhd") == 1);
    CHECK(!send(16, 0, bstr_at("Amiga/x.vhd"), 0) && res2 == 202);
    CHECK(!wr_open(1006, "Amiga/x.vhd") && res2 == 202);
    CHECK(!rename_to("Amiga", "Other") && res2 == 202);
    h6_dosdir_keep(0);
    CHECK(rename_to("Amiga", "Other") && send(16, 0, bstr_at("Other/x.vhd"), 0));
    h6_dosdir_store(0);
    h6_dosdir_folder("baremetal/shared");
}

/* the configuration says read-only, on a stick that can be written; then again as before */
static void read_only(void)
{
    static const uint32_t writes[] = { 9, 16, 17, 21, 22, 28, 34, 1004, 1006, 1021, 1036 };

    start(0);
    h6_dosdir_store(teststore(rw));
    h6_dosdir_read_only(1);
    startup_ok();
    memcpy(pristine, image, (size_t)SECTORS * 512);
    for (unsigned i = 0; i < sizeof writes / sizeof *writes; i++)
        CHECK(send(writes[i], 0, 0, 0) == 0 && res2 == 214);
    CHECK(!wr_open(1006, "new") && res2 == 214);
    CHECK(!wr_open(1004, "sub/inner") && res2 == 214);
    CHECK(!send(16, 0, bstr_at("empty"), 0) && res2 == 214);
    CHECK(!send(22, 0, bstr_at("drawer"), 0) && res2 == 214);
    CHECK(!rename_to("empty", "full") && res2 == 214);
    uint32_t f = open_in(0, "sub/inner");
    CHECK(f && send('R', f, BUFFER, 2000) == 1000 && data_is(8, 0, 1000, 1000));
    CHECK(send('W', f, BUFFER, 10) == 0xffffffffu && res2 == 214);
    CHECK(send(1022, f, 0, 0) == 0xffffffffu && res2 == 214);
    CHECK(send(1007, f, 0, 0));
    CHECK(send(25, FIB >> 2, 0, 0) && peek(FIB + 8) == 80);         /* "Info": read only, and with its real size */
    CHECK(peek(FIB + 12) != 0x10000 && peek(FIB + 16) < peek(FIB + 12));
    CHECK(!memcmp(pristine, image, (size_t)SECTORS * 512));
    h6_dosdir_read_only(0);
    CHECK(send(25, FIB >> 2, 0, 0) && peek(FIB + 8) == 82);
    uint32_t made = send(22, 0, bstr_at("drawer"), 0);
    CHECK(made && send(15, made, 0, 0));
    h6_dosdir_store(0);
}

int main(int argc, char **argv)
{
    h6_queue_init(queued_write, queued_flush);
    int rounds = argc > 1 ? atoi(argv[1]) : 200000;

    image = calloc(SECTORS, 512);
    pristine = calloc(SECTORS, 512);
    ram = calloc(RAM_TOP, 1);                   /* exactly the Amiga's memory, so that a step past it is caught */
    if (!image || !pristine || !ram)
        return 2;
    h6_dosdir_memory((uintptr_t)ram, RAM_TOP);

    board();
    writing();
    whole_stick();
    read_only();
    for (int exfat = 0; exfat < 2; exfat++) {
        scripted(exfat);
        if (!exfat)                     /* the test's exFAT image takes no new files */
            relabel(exfat);
        random_packets(exfat, rounds, 0);
    }
    random_packets(0, rounds / 4, 1);
    printf("%d checks, %d failed; %d random packets\n", checks, failures, rounds * 2);
    free(image);
    free(pristine);
    free(ram);
    return failures != 0;
}
