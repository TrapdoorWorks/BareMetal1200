/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * h6/ecm_h6.c against a pretend USB stack and adapter, on a PC. See mock.sh.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ecm_h6.h"

static int checks, failed_checks;
#define CHECK(x) do { checks++; if (!(x)) { failed_checks++; printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

/* ---- the pretend stack: per pipe, the transfers queued, oldest first --------------------------------------------- */

#define QUEUE 64
static struct { uint8_t *buffer; uint32_t length; } queued[ECM_PIPES][QUEUE];
static int count[ECM_PIPES], recoveries[ECM_PIPES], overflow;
static int opened, set_interface, filter, fail_open, fail_interface, fail_filter, fail_mac, fail_alloc;
static void *blocks[64];
static int block_count;

static int mock_control(void *dev, int reqtype, int request, int value, int index, void *data, int length)
{
    (void)dev;
    if (reqtype == 0x80 && request == 6) {
        static const char mac[] = "00E04c6801aF";
        uint8_t *s = data;
        if (fail_mac || (value >> 8) != 3 || (value & 0xff) != 3 || length < 26)
            return -1;
        s[0] = 26; s[1] = 3;
        for (int i = 0; i < 12; i++) { s[2 + 2 * i] = mac[i]; s[3 + 2 * i] = 0; }
        return 26;
    }
    if (reqtype == 0x01 && request == 11) {
        set_interface = (index << 8) | value;
        return fail_interface ? -1 : 0;
    }
    if (reqtype == 0x21 && request == 0x43) {
        filter = value;
        return fail_filter ? -1 : 0;
    }
    return -1;
}

static int mock_open(void *dev, const struct ecm_h6_config *c) { (void)dev; (void)c; opened++; return fail_open ? -1 : 0; }

static void *mock_alloc(void *dev, uint32_t size, uint32_t align)
{
    (void)dev;
    if (fail_alloc)
        return NULL;
    size = (size + align - 1) / align * align;
    void *p = aligned_alloc(align, size);       /* exact size: the address sanitiser sees an overrun */
    memset(p, 0, size);
    blocks[block_count++] = p;
    return p;
}

static void mock_submit(void *dev, int pipe, void *buffer, uint32_t length)
{
    (void)dev;
    if (count[pipe] >= QUEUE) { overflow = 1; return; }
    queued[pipe][count[pipe]].buffer = buffer;
    queued[pipe][count[pipe]++].length = length;
}

static void mock_recover(void *dev, int pipe) { (void)dev; recoveries[pipe]++; count[pipe] = 0; }

static const struct ecm_h6_usb mock = { NULL, mock_control, mock_open, mock_alloc, mock_submit, mock_recover };

/* the oldest transfer of a pipe: taken off the queue, then reported */
static uint8_t *take(int pipe, uint32_t *length)
{
    uint8_t *b = queued[pipe][0].buffer;
    if (length)
        *length = queued[pipe][0].length;
    memmove(queued[pipe], queued[pipe] + 1, (size_t)--count[pipe] * sizeof queued[pipe][0]);
    return b;
}

static void arrive(int pipe, const void *data, uint32_t length)
{
    CHECK(count[pipe] > 0);
    uint32_t room;
    uint8_t *b = take(pipe, &room);
    CHECK(length <= room);
    memcpy(b, data, length);
    ecm_h6_complete(pipe, 1, length);
}

/* what leaves: everything queued on OUT, put together into frames as the adapter would by the packet sizes */
static uint8_t wire[64][4096];
static uint32_t wire_length[64];
static int wire_frames;

static void drain_out(int packet)
{
    static uint32_t have;
    while (count[ECM_PIPE_OUT]) {
        uint32_t n;
        uint8_t *b = take(ECM_PIPE_OUT, &n);
        memcpy(wire[wire_frames % 64] + have, b, n);
        have += n;
        if (n == 0 || n % packet) {             /* a short or empty packet ends the frame */
            wire_length[wire_frames++ % 64] = have;
            have = 0;
        }
        ecm_h6_complete(ECM_PIPE_OUT, 1, n);
        ecm_h6_service();
    }
}

/* ---- descriptors: an RTL8153-like configuration 2 --------------------------------------------------------------- */

static const uint8_t rtl[] = {
    9, 2, 98, 0, 2, 2, 0, 0xa0, 0x20,
    9, 4, 0, 0, 1, 2, 6, 0, 5,
    5, 0x24, 0, 0x10, 0x01,
    5, 0x24, 6, 0, 1,
    13, 0x24, 0x0f, 3, 0, 0, 0, 0, 0xea, 0x05, 0, 0, 0,
    7, 5, 0x83, 3, 16, 0, 8,
    6, 0x30, 0, 0, 16, 0,
    9, 4, 1, 0, 0, 10, 0, 0, 0,
    9, 4, 1, 1, 2, 10, 0, 0, 4,
    7, 5, 0x81, 2, 0x00, 0x04, 0,
    6, 0x30, 3, 0, 0, 0,
    7, 5, 0x02, 2, 0x00, 0x04, 0,
    6, 0x30, 3, 0, 0, 0,
};

static const uint8_t vendor[] = {
    9, 2, 39, 0, 1, 1, 0, 0xa0, 0x20,
    9, 4, 0, 0, 3, 0xff, 0xff, 0, 0,
    7, 5, 0x81, 2, 0, 2, 0,
    7, 5, 0x02, 2, 0, 2, 0,
    7, 5, 0x83, 3, 2, 0, 8,
};

static struct ecm_h6_config config;

static void test_parse(void)
{
    struct ecm_h6_config c;

    CHECK(ecm_h6_parse(rtl, sizeof rtl, &c));
    CHECK(c.config_value == 2 && c.comm_interface == 0 && c.data_interface == 1 && c.data_alternate == 1);
    CHECK(c.mac_string == 3 && c.max_segment == 1514);
    CHECK(c.in_address == 0x81 && c.out_address == 0x02 && c.int_address == 0x83);
    CHECK(c.in_packet == 1024 && c.out_packet == 1024 && c.int_packet == 16 && c.int_interval == 8);
    CHECK(c.in_burst == 3 && c.out_burst == 3);
    CHECK(!ecm_h6_parse(vendor, sizeof vendor, &c));
    config = c;

    /* cut short anywhere, and damaged at random: no reading outside, which the sanitiser would report */
    for (int n = 0; n <= (int)sizeof rtl; n++) {
        uint8_t *p = malloc(n ? n : 1);
        memcpy(p, rtl, n);
        ecm_h6_parse(p, n, &c);
        free(p);
    }
    srand(1);
    for (int i = 0; i < 200000; i++) {
        int n = 9 + rand() % (sizeof rtl - 8);
        uint8_t *p = malloc(n);
        memcpy(p, rtl, n);
        for (int k = rand() % 6; k >= 0; k--)
            p[rand() % n] = rand();
        if (ecm_h6_parse(p, n, &c))
            CHECK(c.in_packet && c.out_packet && c.in_packet <= 2048 && c.out_packet <= 2048 && c.int_packet <= 64);
        free(p);
    }
}

static void fresh(int packet)
{
    for (int i = 0; i < block_count; i++)
        free(blocks[i]);
    block_count = 0;
    memset(count, 0, sizeof count);
    memset(recoveries, 0, sizeof recoveries);
    opened = overflow = fail_open = fail_interface = fail_filter = fail_mac = fail_alloc = 0;
    set_interface = filter = -1;
    wire_frames = 0;
    ecm_h6_reset();
    config.in_packet = config.out_packet = packet;
}

static void up(int packet)
{
    fresh(packet);
    CHECK(ecm_h6_attach(&mock, &config) == 0);
}

static struct ecm_h6_stats stats(void)
{
    struct ecm_h6_stats s;
    ecm_h6_stats(&s);
    return s;
}

static void frame(uint8_t *f, int length, int seed)
{
    for (int i = 0; i < length; i++)
        f[i] = (uint8_t)(seed + i * 7);
}

static void test_attach(void)
{
    uint8_t m[6], f[100] = { 0 };

    fresh(512);
    CHECK(!ecm_h6_present() && ecm_h6_send(f, 100) == -1 && ecm_h6_receive(f, 100) == 0);
    ecm_h6_service();
    CHECK(count[ECM_PIPE_OUT] == 0);

    up(512);
    CHECK(ecm_h6_present() && ecm_h6_link() == -1 && opened == 1);
    CHECK(set_interface == 0x0101 && filter == 0x0e);
    ecm_h6_mac(m);
    CHECK(!memcmp(m, "\x00\xe0\x4c\x68\x01\xaf", 6));
    CHECK(count[ECM_PIPE_IN] == 8 && count[ECM_PIPE_INT] == 1 && count[ECM_PIPE_OUT] == 0);
    CHECK(queued[ECM_PIPE_INT][0].length == 16);
    CHECK(ecm_h6_attach(&mock, &config) == -1);            /* one adapter */

    fresh(512); fail_mac = 1;
    CHECK(ecm_h6_attach(&mock, &config) == 0);
    ecm_h6_mac(m);
    CHECK(m[0] == 0x02);
    fresh(512); fail_filter = 1;
    CHECK(ecm_h6_attach(&mock, &config) == 0);
    fresh(512); fail_open = 1;
    CHECK(ecm_h6_attach(&mock, &config) == -1 && !ecm_h6_present());
    fresh(512); fail_interface = 1;
    CHECK(ecm_h6_attach(&mock, &config) == -1 && !ecm_h6_present());
    fresh(512); fail_alloc = 1;
    CHECK(ecm_h6_attach(&mock, &config) == -1 && !ecm_h6_present());
}

static void test_send(int packet)
{
    uint8_t f[ECM_H6_FRAME_MAX + 1];

    up(packet);
    CHECK(ecm_h6_send(f, 13) == -1 && ecm_h6_send(f, ECM_H6_FRAME_MAX + 1) == -1);
    CHECK(stats().tx_dropped == 2);

    /* every length, so every boundary of every packet size */
    int sent = 0;
    for (int n = 14; n <= ECM_H6_FRAME_MAX; n++) {
        frame(f, n, n);
        CHECK(ecm_h6_send(f, n) == 0);
        ecm_h6_service();
        wire_frames = 0;
        drain_out(packet);
        int want = n < 60 ? 60 : n;
        CHECK(wire_frames == 1 && wire_length[0] == (uint32_t)want);
        CHECK(!memcmp(wire[0], f, n));
        for (int i = n; i < want; i++)
            CHECK(wire[0][i] == 0);
        sent++;
    }
    CHECK(stats().tx_frames == (uint32_t)sent);

    /* the queue: full, then in order, nothing lost or doubled */
    up(packet);
    int taken = 0;
    for (;;) {
        frame(f, 100 + taken, taken);
        if (ecm_h6_send(f, 100 + taken))
            break;
        taken++;
    }
    CHECK(taken == ECM_H6_TX_QUEUE);
    ecm_h6_service();
    CHECK(count[ECM_PIPE_OUT] >= 8 && count[ECM_PIPE_OUT] <= 16);  /* no more than the buffers there are */
    for (int i = 0; i < 40; i++) {                                  /* the queue has room again */
        frame(f, 100 + taken, taken);
        if (!ecm_h6_send(f, 100 + taken))
            taken++;
    }
    drain_out(packet);
    CHECK(wire_frames == taken && taken > ECM_H6_TX_QUEUE && !overflow);
    for (int i = 0; i < wire_frames; i++) {
        frame(f, 100 + i, i);
        CHECK(wire_length[i] == 100u + i && !memcmp(wire[i], f, 100 + i));
    }
    CHECK(stats().tx_frames == (uint32_t)taken);
}

static void test_receive(void)
{
    uint8_t f[2048], g[2048];

    up(512);
    for (int i = 0; i < 1000; i++) {                /* many times round the buffers and the queue */
        int n = 14 + (i * 37) % (ECM_H6_FRAME_MAX - 13);
        frame(f, n, i);
        arrive(ECM_PIPE_IN, f, n);
        CHECK(count[ECM_PIPE_IN] == 8);
        CHECK(ecm_h6_receive(g, sizeof g) == n && !memcmp(f, g, n));
    }
    CHECK(ecm_h6_receive(g, sizeof g) == 0 && stats().rx_frames == 1000 && stats().rx_dropped == 0);

    /* nobody reading: the newest are dropped, and receiving goes on */
    up(512);
    for (int i = 0; i < ECM_H6_RX_QUEUE + 5; i++) {
        frame(f, 64, i);
        arrive(ECM_PIPE_IN, f, 64);
    }
    CHECK(stats().rx_frames == ECM_H6_RX_QUEUE + 5 && stats().rx_dropped == 5 && count[ECM_PIPE_IN] == 8);
    for (int i = 0; i < ECM_H6_RX_QUEUE; i++) {
        frame(f, 64, i);
        CHECK(ecm_h6_receive(g, sizeof g) == 64 && !memcmp(f, g, 64));
    }
    CHECK(ecm_h6_receive(g, sizeof g) == 0);

    /* an empty transfer, a runt, a frame too long, one that goes on over three buffers */
    up(512);
    frame(f, 2048, 3);
    arrive(ECM_PIPE_IN, f, 0);
    CHECK(stats().rx_frames == 0);
    arrive(ECM_PIPE_IN, f, 13);
    arrive(ECM_PIPE_IN, f, ECM_H6_FRAME_MAX + 1);
    arrive(ECM_PIPE_IN, f, 2048);
    arrive(ECM_PIPE_IN, f, 2048);
    arrive(ECM_PIPE_IN, f, 100);
    CHECK(stats().rx_frames == 3 && stats().rx_dropped == 3);
    arrive(ECM_PIPE_IN, f, 100);
    CHECK(ecm_h6_receive(g, sizeof g) == 100 && !memcmp(f, g, 100) && ecm_h6_receive(g, sizeof g) == 0);
    arrive(ECM_PIPE_IN, f, 2048);
    arrive(ECM_PIPE_IN, f, 0);                      /* exactly a buffer, ended by an empty packet */
    arrive(ECM_PIPE_IN, f, 70);
    CHECK(ecm_h6_receive(g, sizeof g) == 70);

    /* the reader's buffer is too small: that frame goes, the next comes */
    arrive(ECM_PIPE_IN, f, 500);
    arrive(ECM_PIPE_IN, f, 80);
    uint32_t before = stats().rx_dropped;
    CHECK(ecm_h6_receive(g, 100) == 80 && stats().rx_dropped == before + 1);
}

static void test_link(void)
{
    static const uint8_t up_[8] = { 0xa1, 0, 1, 0, 0, 0, 0, 0 }, down[8] = { 0xa1, 0, 0, 0, 0, 0, 0, 0 };
    static const uint8_t speed[16] = { 0xa1, 0x2a, 0, 0, 1, 0, 8, 0, 0x00, 0xca, 0x9a, 0x3b, 0x00, 0xe1, 0xf5, 0x05 };

    up(512);
    arrive(ECM_PIPE_INT, up_, 8);
    CHECK(ecm_h6_link() == 1 && count[ECM_PIPE_INT] == 1);
    arrive(ECM_PIPE_INT, down, 8);
    CHECK(ecm_h6_link() == 0);
    arrive(ECM_PIPE_INT, speed, 16);
    CHECK(stats().down_mbps == 1000 && stats().up_mbps == 100 && ecm_h6_link() == 0);
    arrive(ECM_PIPE_INT, speed, 8);                 /* in two pieces */
    arrive(ECM_PIPE_INT, speed + 8, 8);
    arrive(ECM_PIPE_INT, up_, 8);
    CHECK(ecm_h6_link() == 1);
    static const uint8_t junk[8] = { 1, 2, 3, 4, 5, 6, 0xff, 0xff };
    arrive(ECM_PIPE_INT, junk, 8);
    arrive(ECM_PIPE_INT, down, 8);
    CHECK(ecm_h6_link() == 0);
}

static void test_probe(void)
{
    static const uint8_t up_[8] = { 0xa1, 0, 1, 0, 0, 0, 0, 0 }, down[8] = { 0xa1, 0, 0, 0, 0, 0, 0, 0 };

    ecm_h6_probe(1);
    up(512);
    ecm_h6_service();
    drain_out(512);
    CHECK(wire_frames == 1 && wire_length[0] == 60 && stats().tx_frames == 1);
    CHECK(wire[0][0] == 0xff && wire[0][12] == 8 && wire[0][13] == 6 && wire[0][21] == 1 && wire[0][38] == 169);
    CHECK(wire[0][28] == 0 && wire[0][31] == 0);        /* no sender's address is claimed */
    arrive(ECM_PIPE_INT, up_, 8);
    ecm_h6_service();
    drain_out(512);
    arrive(ECM_PIPE_INT, up_, 8);                       /* still up: no second one */
    ecm_h6_service();
    drain_out(512);
    CHECK(wire_frames == 2);
    arrive(ECM_PIPE_INT, down, 8);
    arrive(ECM_PIPE_INT, up_, 8);
    ecm_h6_service();
    drain_out(512);
    CHECK(wire_frames == 3);
    ecm_h6_probe(0);
    up(512);
    ecm_h6_service();
    CHECK(count[ECM_PIPE_OUT] == 0);
}

static void test_errors(void)
{
    uint8_t f[600] = { 1, 2, 3 }, g[600];

    up(512);
    CHECK(ecm_h6_send(f, 600) == 0 && ecm_h6_send(f, 100) == 0);
    ecm_h6_service();
    CHECK(count[ECM_PIPE_OUT] == 3);
    ecm_h6_complete(ECM_PIPE_OUT, 0, 0);
    CHECK(recoveries[ECM_PIPE_OUT] == 1 && stats().errors == 1 && stats().tx_dropped == 2);
    CHECK(ecm_h6_send(f, 100) == 0);                /* queued, and held while the endpoint is down */
    ecm_h6_service();
    CHECK(count[ECM_PIPE_OUT] == 0);
    ecm_h6_recovered(ECM_PIPE_OUT, 1);
    ecm_h6_service();
    drain_out(512);
    CHECK(wire_frames == 1 && stats().tx_frames == 1);

    ecm_h6_complete(ECM_PIPE_IN, 0, 0);
    CHECK(recoveries[ECM_PIPE_IN] == 1 && count[ECM_PIPE_IN] == 0);
    ecm_h6_recovered(ECM_PIPE_IN, 1);
    CHECK(count[ECM_PIPE_IN] == 8);
    arrive(ECM_PIPE_IN, f, 100);
    CHECK(ecm_h6_receive(g, sizeof g) == 100);

    ecm_h6_complete(ECM_PIPE_INT, 0, 0);
    ecm_h6_recovered(ECM_PIPE_INT, 1);
    CHECK(count[ECM_PIPE_INT] == 1);

    /* error after error: given up, not for ever */
    up(512);
    int tries = 0;
    while (!stats().dead && tries < 100) {
        ecm_h6_complete(ECM_PIPE_IN, 0, 0);
        ecm_h6_recovered(ECM_PIPE_IN, 1);
        tries++;
    }
    CHECK(stats().dead && tries == 9 && ecm_h6_link() == 0);
    CHECK(ecm_h6_send(f, 100) == -1);
    ecm_h6_complete(ECM_PIPE_IN, 1, 100);

    /* a transfer that goes well in between starts the count again */
    up(512);
    for (int i = 0; i < 30; i++) {
        ecm_h6_complete(ECM_PIPE_IN, 0, 0);
        ecm_h6_recovered(ECM_PIPE_IN, 1);
        arrive(ECM_PIPE_IN, f, 100);
    }
    CHECK(!stats().dead);

    ecm_h6_complete(ECM_PIPE_IN, 0, 0);
    ecm_h6_recovered(ECM_PIPE_IN, 0);
    CHECK(stats().dead);
}

int main(void)
{
    test_parse();
    test_attach();
    test_send(64);
    test_send(512);
    test_send(1024);
    test_receive();
    test_link();
    test_probe();
    test_errors();
    fresh(512);
    printf("%d checks, %d failed\n", checks, failed_checks);
    return failed_checks != 0;
}
