/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * USB CDC-ECM Ethernet. See ecm_h6.h. No controller registers here: all of that is behind struct ecm_h6_usb, so the
 * driver also runs on a PC against a pretend adapter (ecmtest/mock.c).
 *
 * A frame ends where the device sends, or is sent, a packet shorter than the endpoint's packet size, an empty one when
 * the frame fills its last packet exactly.
 */

#include <stddef.h>
#include <stdint.h>

#include "ecm_h6.h"

#define RX_BUFFERS      8               /* transfers waiting for the adapter */
#define TX_BUFFERS      8
#define BUFFER          2048            /* more than a frame, a whole number of packets at every speed */
#define INT_BUFFER      64
#define MOST_ERRORS     8               /* in a row on one pipe, then the adapter is left alone */
#define MIN_FRAME       60

#define SET_INTERFACE               11
#define SET_ETHERNET_PACKET_FILTER  0x43
/* all multicast, directed and broadcast: what Linux's cdc_ether sets */
#define PACKET_FILTER               (0x02 | 0x04 | 0x08)

struct slot {
    uint32_t length;
    uint8_t data[ECM_H6_FRAME_MAX] __attribute__((aligned(8)));
};

typedef uint64_t __attribute__((may_alias)) word;

/* one writer moves head, one reader moves tail; both only count up */
static struct slot rx_queue[ECM_H6_RX_QUEUE], tx_queue[ECM_H6_TX_QUEUE];
static uint32_t rx_head, rx_tail, tx_head, tx_tail;

static struct ecm_h6_usb usb;
static struct ecm_h6_config cfg;
static struct ecm_h6_stats stats;
static uint32_t tx_refused;             /* the sender's own drops */
static uint32_t rx_too_long;            /* the receiver's own */

static uint8_t *rx_dma[RX_BUFFERS], *tx_dma[TX_BUFFERS], *int_dma;
static uint32_t rx_next;                /* the buffer the oldest waiting transfer fills */
static int rx_skip;                     /* in the middle of something too long to be a frame */

/* transfers on the way out, in order: the ones that end a frame are marked */
static uint8_t out_last[2 * TX_BUFFERS];
static uint32_t out_first, out_count, frames_out, tx_buffer;

static uint8_t notice[16];
static uint32_t notice_got;

static int halted[ECM_PIPES], failures[ECM_PIPES];
static int probe_wanted, probe_due;

static uint32_t load(const uint32_t *p)
{
    return __atomic_load_n(p, __ATOMIC_ACQUIRE);
}

static void store(uint32_t *p, uint32_t v)
{
    __atomic_store_n(p, v, __ATOMIC_RELEASE);
}

/*
 * The transfer buffers are uncached, where each access goes to memory: eight bytes at a time. They and the queues'
 * frames are aligned for that. volatile keeps each access as written.
 */
static void copy_in(uint8_t *to, const uint8_t *dma, uint32_t n)
{
    uint32_t i = 0;
    for (; i + 8 <= n; i += 8)
        *(word *)(to + i) = *(const volatile word *)(dma + i);
    for (; i < n; i++)
        to[i] = *(const volatile uint8_t *)(dma + i);
}

static void copy_out(uint8_t *dma, const uint8_t *from, uint32_t n)
{
    uint32_t i = 0;
    for (; i + 8 <= n; i += 8)
        *(volatile word *)(dma + i) = *(const word *)(from + i);
    for (; i < n; i++)
        *(volatile uint8_t *)(dma + i) = from[i];
}

/* ---- the descriptors ---------------------------------------------------------------------------------------------- */

int ecm_h6_parse(const uint8_t *d, int length, struct ecm_h6_config *c)
{
    struct ecm_h6_config found = { 0 };
    int comm = 0, data = 0, data_wanted = -1, ethernet = 0;
    int interface = -1, alternate = 0;
    int in = 0, out = 0, in_packet = 0, out_packet = 0, in_burst = 0, out_burst = 0;
    int last = 0;               /* the endpoint a SuperSpeed companion descriptor would belong to */

    if (length < 9 || d[1] != 2)
        return 0;
    found.config_value = d[5];

    for (int i = 0; i + 2 <= length && d[i] >= 2 && i + d[i] <= length; i += d[i]) {
        int size = d[i], type = d[i + 1];

        if (type == 4 && size >= 9) {
            interface = d[i + 2];
            alternate = d[i + 3];
            comm = d[i + 5] == 2 && d[i + 6] == 6;              /* communications, Ethernet control model */
            data = d[i + 5] == 0x0a && interface == data_wanted;
            if (comm) {
                found.comm_interface = interface;
                data_wanted = interface + 1;                    /* unless the union descriptor says otherwise */
            }
            in = out = 0;
            last = 0;
        } else if (type == 0x24 && comm && size >= 3) {
            if (d[i + 2] == 6 && size >= 5) {                   /* union */
                data_wanted = d[i + 4];
            } else if (d[i + 2] == 0x0f && size >= 13) {        /* Ethernet */
                found.mac_string = d[i + 3];
                found.max_segment = d[i + 8] | (d[i + 9] << 8);
                ethernet = 1;
            }
        } else if (type == 5 && size >= 7) {
            int address = d[i + 2], kind = d[i + 3] & 3, packet = d[i + 4] | ((d[i + 5] & 7) << 8);

            last = 0;
            if (comm && kind == 3 && (address & 0x80)) {
                found.int_address = address;
                found.int_packet = packet;
                found.int_interval = d[i + 6];
            } else if (data && kind == 2) {
                if (address & 0x80) {
                    in = address;
                    in_packet = packet;
                    last = 1;
                } else {
                    out = address;
                    out_packet = packet;
                    last = 2;
                }
            }
        } else if (type == 0x30 && size >= 3) {
            if (last == 1)
                in_burst = d[i + 2];
            else if (last == 2)
                out_burst = d[i + 2];
            last = 0;
        }

        /* the first setting of the data interface with both bulk endpoints (setting 0 has none) */
        if (data && in && out && !found.in_address) {
            found.data_interface = interface;
            found.data_alternate = alternate;
            found.in_address = in;
            found.out_address = out;
            found.in_packet = in_packet;
            found.out_packet = out_packet;
        }
        if (data && found.in_address && alternate == found.data_alternate) {
            found.in_burst = in_burst;
            found.out_burst = out_burst;
        }
    }

    if (!ethernet || !found.in_address || !found.in_packet || !found.out_packet ||
        found.in_packet > BUFFER || found.out_packet > BUFFER || found.int_packet > INT_BUFFER)
        return 0;
    if (!found.max_segment)
        found.max_segment = ECM_H6_FRAME_MAX;
    *c = found;
    return 1;
}

/* ---- setting up --------------------------------------------------------------------------------------------------- */

void ecm_h6_reset(void)
{
    stats = (struct ecm_h6_stats){ .link = -1 };
    usb = (struct ecm_h6_usb){ 0 };
    rx_head = rx_tail = tx_head = tx_tail = 0;
    tx_refused = rx_too_long = 0;
    rx_next = 0;
    rx_skip = 0;
    out_first = out_count = frames_out = tx_buffer = 0;
    notice_got = 0;
    probe_due = 0;
    for (int i = 0; i < ECM_PIPES; i++)
        halted[i] = failures[i] = 0;
}

static int hex(int c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    return -1;
}

/* the address comes as twelve hexadecimal digits in a string descriptor */
static int read_mac(void)
{
    uint8_t s[64];
    int got = usb.control(usb.device, 0x80, 6, 0x300 | cfg.mac_string, 0x409, s, sizeof s);

    if (!cfg.mac_string || got < 26 || s[1] != 3 || s[0] < 26)
        return 0;
    for (int i = 0; i < 12; i++) {
        int v = hex(s[2 + 2 * i]);
        if (v < 0 || s[3 + 2 * i])
            return 0;
        stats.mac[i / 2] = i & 1 ? stats.mac[i / 2] | v : v << 4;
    }
    return 1;
}

static void post_in(void)
{
    for (uint32_t i = 0; i < RX_BUFFERS; i++)
        usb.submit(usb.device, ECM_PIPE_IN, rx_dma[(rx_next + i) % RX_BUFFERS], BUFFER);
}

static void post_int(void)
{
    usb.submit(usb.device, ECM_PIPE_INT, int_dma, cfg.int_packet);
}

int ecm_h6_attach(const struct ecm_h6_usb *u, const struct ecm_h6_config *c)
{
    if (stats.present)
        return -1;                      /* one adapter */
    usb = *u;
    cfg = *c;

    for (int i = 0; i < RX_BUFFERS; i++)
        if (!(rx_dma[i] = usb.dma_alloc(usb.device, BUFFER, BUFFER)))
            return -1;
    for (int i = 0; i < TX_BUFFERS; i++)
        if (!(tx_dma[i] = usb.dma_alloc(usb.device, BUFFER, BUFFER)))
            return -1;
    if (!(int_dma = usb.dma_alloc(usb.device, INT_BUFFER, INT_BUFFER)))
        return -1;

    if (!read_mac()) {
        /* made up, locally administered: better than none */
        static const uint8_t fallback[6] = { 0x02, 0x41, 0x31, 0x32, 0x30, 0x30 };
        for (int i = 0; i < 6; i++)
            stats.mac[i] = fallback[i];
    }
    if (usb.open(usb.device, &cfg))
        return -1;
    if (usb.control(usb.device, 0x01, SET_INTERFACE, cfg.data_alternate, cfg.data_interface, NULL, 0) < 0)
        return -1;
    /* an adapter that refuses the filter still passes frames addressed to it */
    usb.control(usb.device, 0x21, SET_ETHERNET_PACKET_FILTER, PACKET_FILTER, cfg.comm_interface, NULL, 0);

    stats.present = 1;
    probe_due = probe_wanted;
    post_in();
    if (cfg.int_address)
        post_int();
    return 0;
}

/* ---- what arrives ------------------------------------------------------------------------------------------------- */

static void received(const uint8_t *dma, uint32_t length)
{
    uint32_t head = rx_head;

    stats.rx_frames++;
    if (length < 14 || length > ECM_H6_FRAME_MAX || head - load(&rx_tail) >= ECM_H6_RX_QUEUE) {
        stats.rx_dropped++;
        return;
    }
    struct slot *s = &rx_queue[head % ECM_H6_RX_QUEUE];
    s->length = length;
    copy_in(s->data, dma, length);
    store(&rx_head, head + 1);
}

/* notifications: eight bytes, and for some as many again of data; a small endpoint sends them in pieces */
static void notification(uint32_t got)
{
    const volatile uint8_t *p = int_dma;

    for (uint32_t i = 0; i < got && notice_got < sizeof notice; i++)
        notice[notice_got++] = p[i];
    if (notice_got < 8)
        return;
    uint32_t data = notice[6] | (notice[7] << 8);
    if (notice[0] != 0xa1 || data > sizeof notice - 8) {
        notice_got = 0;                 /* not something known: start again */
        return;
    }
    if (notice_got < 8 + data)
        return;

    if (notice[1] == 0x00) {                                    /* NETWORK_CONNECTION */
        int up = notice[2] != 0;
        if (up && stats.link != 1)
            probe_due = probe_wanted;
        stats.link = up;
    } else if (notice[1] == 0x2a && data == 8) {                /* CONNECTION_SPEED_CHANGE, bits per second */
        uint32_t down = notice[8] | (notice[9] << 8) | (notice[10] << 16) | ((uint32_t)notice[11] << 24);
        uint32_t up = notice[12] | (notice[13] << 8) | (notice[14] << 16) | ((uint32_t)notice[15] << 24);
        stats.down_mbps = down / 1000000;
        stats.up_mbps = up / 1000000;
    }
    notice_got = 0;
}

static void failed(int pipe)
{
    stats.errors++;
    if (pipe == ECM_PIPE_OUT) {
        /* everything on the way out is lost with the endpoint */
        stats.tx_dropped += frames_out;
        frames_out = out_count = 0;
    }
    if (pipe == ECM_PIPE_IN)
        rx_skip = 0;
    if (pipe == ECM_PIPE_INT)
        notice_got = 0;
    halted[pipe] = 1;
    if (++failures[pipe] > MOST_ERRORS) {
        stats.dead = 1;
        stats.link = 0;
        return;
    }
    usb.recover(usb.device, pipe);
}

void ecm_h6_complete(int pipe, int ok, uint32_t length)
{
    if (!stats.present || stats.dead || halted[pipe])
        return;
    if (!ok) {
        failed(pipe);
        return;
    }
    failures[pipe] = 0;

    if (pipe == ECM_PIPE_IN) {
        uint8_t *buffer = rx_dma[rx_next];
        rx_next = (rx_next + 1) % RX_BUFFERS;

        if (length >= BUFFER) {             /* it goes on: not a frame */
            if (!rx_skip) {
                stats.rx_frames++;
                stats.rx_dropped++;
            }
            rx_skip = 1;
        } else if (rx_skip) {
            rx_skip = 0;                    /* its end */
        } else if (length) {
            received(buffer, length);       /* empty: the end of one that filled its last packet */
        }
        usb.submit(usb.device, ECM_PIPE_IN, buffer, BUFFER);
    } else if (pipe == ECM_PIPE_OUT) {
        if (!out_count)
            return;
        if (out_last[out_first]) {
            stats.tx_frames++;
            frames_out--;
        }
        out_first = (out_first + 1) % (2 * TX_BUFFERS);
        out_count--;
    } else if (pipe == ECM_PIPE_INT) {
        notification(length);
        post_int();
    }
}

void ecm_h6_recovered(int pipe, int ok)
{
    if (!stats.present || stats.dead || !halted[pipe])
        return;
    if (!ok) {
        stats.dead = 1;
        stats.link = 0;
        return;
    }
    halted[pipe] = 0;
    if (pipe == ECM_PIPE_IN)
        post_in();
    else if (pipe == ECM_PIPE_INT)
        post_int();
}

/* ---- what leaves -------------------------------------------------------------------------------------------------- */

static void out_submit(uint8_t *buffer, uint32_t length, int last)
{
    out_last[(out_first + out_count) % (2 * TX_BUFFERS)] = last;
    out_count++;
    usb.submit(usb.device, ECM_PIPE_OUT, buffer, length);
}

/*
 * One frame, already in the buffer. The whole packets go as one transfer and what is left, or nothing, as another: on
 * the wire that is the same as one transfer that ends with a short or an empty packet, and it needs no flag from the
 * controller. (QEMU's usb-net also wants to see the short packet by itself.)
 */
static void transmit(uint8_t *buffer, uint32_t length)
{
    uint32_t whole = length - length % cfg.out_packet;

    frames_out++;
    if (whole)
        out_submit(buffer, whole, 0);
    out_submit(buffer + whole, length - whole, 1);
}

static uint8_t *tx_take(void)
{
    uint8_t *buffer = tx_dma[tx_buffer];
    tx_buffer = (tx_buffer + 1) % TX_BUFFERS;
    return buffer;
}

static void send_probe(void)
{
    uint8_t f[MIN_FRAME] __attribute__((aligned(8))) = { 0 };

    for (int i = 0; i < 6; i++) {
        f[i] = 0xff;
        f[6 + i] = f[22 + i] = stats.mac[i];
    }
    f[12] = 0x08; f[13] = 0x06;                                 /* ARP */
    f[15] = 1; f[16] = 0x08; f[18] = 6; f[19] = 4; f[21] = 1;   /* a request, Ethernet and IPv4 */
    f[38] = 169; f[39] = 254; f[40] = 77; f[41] = 77;           /* asked about; the sender's address stays 0 */

    uint8_t *buffer = tx_take();
    copy_out(buffer, f, sizeof f);
    transmit(buffer, sizeof f);
}

void ecm_h6_service(void)
{
    if (!stats.present || stats.dead || halted[ECM_PIPE_OUT])
        return;

    if (probe_due && frames_out < TX_BUFFERS) {
        probe_due = 0;
        send_probe();
    }

    uint32_t tail = tx_tail;
    while (frames_out < TX_BUFFERS && tail != load(&tx_head)) {
        const struct slot *s = &tx_queue[tail % ECM_H6_TX_QUEUE];
        uint32_t length = s->length;
        uint8_t *buffer = tx_take();

        copy_out(buffer, s->data, length);
        store(&tx_tail, ++tail);
        transmit(buffer, length);
    }
}

/* ---- the network side --------------------------------------------------------------------------------------------- */

int ecm_h6_send(const void *frame, uint32_t length)
{
    uint32_t head = tx_head;

    if (!stats.present || stats.dead || length < 14 || length > ECM_H6_FRAME_MAX ||
        head - load(&tx_tail) >= ECM_H6_TX_QUEUE) {
        tx_refused++;
        return -1;
    }
    struct slot *s = &tx_queue[head % ECM_H6_TX_QUEUE];
    const uint8_t *from = frame;

    for (uint32_t i = 0; i < length; i++)
        s->data[i] = from[i];
    for (uint32_t i = length; i < MIN_FRAME; i++)
        s->data[i] = 0;
    s->length = length < MIN_FRAME ? MIN_FRAME : length;
    store(&tx_head, head + 1);
    return 0;
}

int ecm_h6_receive(void *frame, uint32_t size)
{
    uint32_t tail = rx_tail;

    while (tail != load(&rx_head)) {
        const struct slot *s = &rx_queue[tail % ECM_H6_RX_QUEUE];
        uint32_t length = s->length;

        if (length <= size) {
            uint8_t *to = frame;
            for (uint32_t i = 0; i < length; i++)
                to[i] = s->data[i];
            store(&rx_tail, tail + 1);
            return length;
        }
        rx_too_long++;
        store(&rx_tail, ++tail);
    }
    return 0;
}

int ecm_h6_present(void)
{
    return stats.present;
}

int ecm_h6_link(void)
{
    return stats.link;
}

void ecm_h6_mac(uint8_t mac[6])
{
    for (int i = 0; i < 6; i++)
        mac[i] = stats.mac[i];
}

void ecm_h6_stats(struct ecm_h6_stats *s)
{
    *s = stats;
    s->tx_dropped += tx_refused;
    s->rx_dropped += rx_too_long;
}

void ecm_h6_probe(int on)
{
    probe_wanted = on;
    if (!on)
        probe_due = 0;
}
