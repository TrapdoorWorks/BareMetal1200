/* SPDX-License-Identifier: GPL-2.0-only
 * h6/usb_h6.c and ecm_h6.c on QEMU's virt machine, with QEMU's usb-net on its user network: ARP and pings to the
 * gateway, 10.0.2.2, beside a keyboard and a stick. Big-endian like Emu68. The two are included so that a halted
 * endpoint can be provoked. See qemu.sh. */
#include <stdarg.h>
#include <stddef.h>
#include "support.h"
#include "usb_h6.c"
#include "ecm_h6.c"

#define UART    0x09000000UL
#define ECAM    0x3f000000UL
#define BAR     0x10000000UL

static void putch(char c) { *(volatile uint8_t *)UART = c; }

static void number(uint32_t v, int base, int width)
{
    char s[12];
    int n = 0;
    do { s[n++] = "0123456789abcdef"[v % base]; v /= base; } while (v);
    while (n < width) s[n++] = '0';
    while (n) putch(s[--n]);
}

void kprintf(const char *f, ...)
{
    va_list a;
    va_start(a, f);
    for (; *f; f++) {
        if (*f != '%') { putch(*f); continue; }
        int width = 0;
        while (*++f >= '0' && *f <= '9') width = width * 10 + *f - '0';
        if (*f == 's') { const char *s = va_arg(a, const char *); while (*s) putch(*s++); }
        else if (*f == 'd') { int v = va_arg(a, int); if (v < 0) { putch('-'); v = -v; } number(v, 10, width); }
        else number(va_arg(a, uint32_t), 16, width);
    }
    va_end(a);
}

void usb_h6_mouse(int buttons, int dx, int dy) { (void)buttons; (void)dx; (void)dy; }
void usb_h6_keyboard(const uint8_t r[8]) { (void)r; }
void usb_h6_pad(int pad, uint16_t state) { (void)pad; (void)state; }

/* gcc may call these */
void *memcpy(void *d, const void *s, size_t n) { uint8_t *a = d; const uint8_t *b = s; while (n--) *a++ = *b++; return d; }
void *memset(void *d, int c, size_t n) { volatile uint8_t *a = d; while (n--) *a++ = c; return d; }

static uint8_t mac[6], gateway[6], out[1514], in[1600], disk[65536];
static int fails;

#define CHECK(x) do { if (!(x)) { fails++; kprintf("FAIL line %d\n", __LINE__); } } while (0)

static void put16(uint8_t *p, int v) { p[0] = v >> 8; p[1] = v; }

static uint16_t sum(const uint8_t *p, int n)
{
    uint32_t s = 0;
    for (int i = 0; i < n; i++)
        s += i & 1 ? p[i] : p[i] << 8;
    while (s >> 16)
        s = (s & 0xffff) + (s >> 16);
    return ~s;
}

static void header(const uint8_t *to, int type)
{
    for (int i = 0; i < 6; i++) { out[i] = to[i]; out[6 + i] = mac[i]; }
    put16(out + 12, type);
}

static void arp(void)
{
    static const uint8_t all[6] = { 255, 255, 255, 255, 255, 255 };
    header(all, 0x806);
    memset(out + 14, 0, 28);
    out[15] = 1; out[16] = 8; out[18] = 6; out[19] = 4; out[21] = 1;
    memcpy(out + 22, mac, 6);
    out[28] = 10; out[30] = 2; out[31] = 15;
    out[38] = 10; out[40] = 2; out[41] = 2;
    ecm_h6_send(out, 42);
}

/* an echo request in a frame of this many bytes, 42 or more */
static void ping(int length, int sequence)
{
    uint8_t *ip = out + 14, *icmp = out + 34;

    header(gateway, 0x800);
    memset(ip, 0, 20);
    ip[0] = 0x45; ip[8] = 64; ip[9] = 1;
    put16(ip + 2, length - 14);
    put16(ip + 4, sequence);
    ip[12] = 10; ip[14] = 2; ip[15] = 15;
    ip[16] = 10; ip[18] = 2; ip[19] = 2;
    put16(ip + 10, sum(ip, 20));
    memset(icmp, 0, 8);
    icmp[0] = 8;
    put16(icmp + 4, 0x1234);
    put16(icmp + 6, sequence);
    for (int i = 42; i < length; i++)
        out[i] = i * 3 + sequence;
    put16(icmp + 2, sum(icmp, length - 34));
}

/* the answer to the ping in out */
static int is_reply(int n, int length, int sequence)
{
    if (n < length || in[12] != 8 || in[13] != 0 || in[23] != 1 || in[34] != 0 ||
        ((in[40] << 8) | in[41]) != sequence)
        return 0;
    for (int i = 42; i < length; i++)
        if (in[i] != (uint8_t)(i * 3 + sequence))
            return 0;
    return 1;
}

static int receive_within(uint32_t ms)
{
    uint64_t end = now_us() + ms * 1000ULL;
    do {
        usb_h6_poll();
        int n = ecm_h6_receive(in, sizeof in);
        if (n)
            return n;
    } while (now_us() < end);
    return 0;
}

static int pinged(int length, int sequence)
{
    ping(length, sequence);
    if (ecm_h6_send(out, length))
        return 0;
    for (int i = 0; i < 4; i++) {
        int n = receive_within(500);
        if (is_reply(n, length, sequence))
            return 1;
        if (!n)
            break;
    }
    return 0;
}

static void report(const char *what)
{
    struct ecm_h6_stats s;
    ecm_h6_stats(&s);
    kprintf("%s: link %d, tx %d (%d dropped), rx %d (%d dropped), errors %d, dead %d\n", what, s.link, s.tx_frames,
            s.tx_dropped, s.rx_frames, s.rx_dropped, s.errors, s.dead);
}

static void test(void)
{
    ecm_h6_mac(mac);
    for (int i = 0; i < 200 && ecm_h6_link() < 0; i++)
        delay_ms(5);
    report("start");
    CHECK(ecm_h6_link() == 1);

    arp();
    int n = 0;
    for (int i = 0; i < 4; i++) {
        n = receive_within(1000);
        if (n >= 42 && in[13] == 6 && in[21] == 2)
            break;
    }
    CHECK(n >= 42 && in[13] == 6 && in[21] == 2);
    memcpy(gateway, in + 22, 6);
    kprintf("gateway at %02x:%02x:%02x:%02x:%02x:%02x\n", gateway[0], gateway[1], gateway[2], gateway[3], gateway[4],
            gateway[5]);

    /* every frame length, so every multiple of the 64-byte packets both ways */
    int good = 0, all = 0;
    for (int length = 42; length <= 1514; length++, all++) {
        if (pinged(length, length))
            good++;
        else if (all - good < 8)
            kprintf("no reply at length %d\n", length);
    }
    kprintf("pings of 42 to 1514 bytes: %d of %d answered\n", good, all);
    CHECK(good == all);

    /* a burst: many on the way at once */
    good = 0;
    int sent = 0, got = 0;
    uint64_t start = now_us();
    while (got < 2000 && now_us() < start + 20000000) {
        if (sent < 2000 && sent - got < 16) {
            ping(1514, 5000 + sent);
            if (!ecm_h6_send(out, 1514))
                sent++;
        }
        usb_h6_poll();
        if ((n = ecm_h6_receive(in, sizeof in))) {
            got++;
            if (n >= 1514 && in[34] == 0 && ((in[40] << 8) | in[41]) == 5000 + good)
                good++;
        }
    }
    kprintf("burst: %d sent, %d answered in order, %d ms\n", sent, good, (int)((now_us() - start) / 1000));
    CHECK(good == 2000);

    /* the stick while frames are on the way */
    if (usb_h6_disk_sectors()) {
        int reads = 0;
        for (int i = 0; i < 100; i++) {
            ping(1000, 9000 + i);
            ecm_h6_send(out, 1000);
            usb_h6_poll();
            if (!usb_h6_disk(i * 128, 128, disk, 0))
                reads++;
            n = 0;
            for (int k = 0; k < 4 && !is_reply(n, 1000, 9000 + i); k++)
                n = receive_within(500);
            CHECK(is_reply(n, 1000, 9000 + i));
        }
        kprintf("stick: %d reads of 64 KB beside pings\n", reads);
        CHECK(reads == 100);
    }

    /* nobody reading: the queue fills and the rest is dropped, and after that all goes on */
    for (int i = 0; i < 100; i++) {
        ping(200, 100 + i);
        ecm_h6_send(out, 200);
        delay_ms(2);
    }
    delay_ms(200);
    report("unread");
    while (ecm_h6_receive(in, sizeof in))
        ;
    CHECK(pinged(100, 1));

    /*
     * A halted endpoint, for real: QEMU's adapter stalls a transfer of less than 8 bytes on its interrupt endpoint.
     * The driver has to get the controller and the adapter going again from inside the poll, and afterwards the link
     * notifications must arrive as before.
     */
    for (int again = 0; again < 3; again++) {
        static uint8_t *small;
        struct ecm_h6_stats s;
        ecm_h6_stats(&s);
        uint32_t errors = s.errors;
        if (!small)
            small = (uint8_t *)alloc(64, 64);
        net_submit(NULL, ECM_PIPE_INT, small, 4);
        for (int i = 0; i < 4000 && s.errors == errors; i++) {
            delay_ms(5);
            ecm_h6_stats(&s);
        }
        CHECK(s.errors == errors + 1 && !s.dead);
        delay_ms(100);
        stats.link = 0;
        for (int i = 0; i < 4000 && ecm_h6_link() != 1; i++)
            delay_ms(5);
        CHECK(ecm_h6_link() == 1);
        CHECK(pinged(100, 200 + again));
        CHECK(pinged(1514, 300 + again));
        kprintf("interrupt endpoint halted and going again\n");
    }
    report("end");
    kprintf("%s\n", fails ? "FAILED" : "PASSED");
}

void main(void)
{
    for (int dev = 0; dev < 32; dev++) {
        uintptr_t c = ECAM + (dev << 15);
        if ((rd32le(c + 8) >> 8) != 0x0c0330)
            continue;
        wr32le(c + 0x10, BAR);
        wr32le(c + 0x14, 0);
        wr32le(c + 4, rd32le(c + 4) | 6);
        ecm_h6_probe(1);
        usb_h6_init(BAR, 0x44000000, 0x100000);
        kprintf("present %d, stick %d sectors\n", ecm_h6_present(), usb_h6_disk_sectors());
        if (ecm_h6_present())
            test();
        else
            kprintf("FAILED\n");
        for (;;)
            usb_h6_poll();
    }
    kprintf("no xHCI\n");
    for (;;) ;
}
