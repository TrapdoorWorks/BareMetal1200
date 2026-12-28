/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * See ohci_h6.h. Each endpoint has an endpoint descriptor with a ring of transfer descriptors; the one past the last
 * queued is where its list ends. Descriptors stay in their lists; one of a device that has gone is skipped and used
 * again for the next. The done queue is not used: a descriptor says itself when it has ended.
 */

#include <stddef.h>
#include <stdint.h>

#include "ohci_h6.h"
#include "support.h"

#define CONTROL         0x04
#define COMMANDSTATUS   0x08
#define INTERRUPTDISABLE 0x14
#define HCCA            0x18
#define CONTROLHEAD     0x20
#define BULKHEAD        0x28
#define FMINTERVAL      0x34
#define PERIODICSTART   0x40
#define RHDESCRIPTORA   0x48
#define RHSTATUS        0x50
#define PORTSTATUS(p)   (0x54 + 4 * ((p) - 1))

#define CTL_PERIODIC    (1u << 2)
#define CTL_CONTROL     (1u << 4)
#define CTL_BULK        (1u << 5)
#define CTL_RUNNING     (2u << 6)
#define CMD_RESET       (1u << 0)
#define CMD_CONTROL     (1u << 1)
#define CMD_BULK        (1u << 2)

#define PORT_CCS        (1u << 0)
#define PORT_PES        (1u << 1)
#define PORT_PRS        (1u << 4)
#define PORT_PPS        (1u << 8)
#define PORT_LSDA       (1u << 9)
#define PORT_CSC        (1u << 16)
#define PORT_PRSC       (1u << 20)

#define ED_LOW          (1u << 13)
#define ED_SKIP         (1u << 14)
#define ED_HALTED       1u
#define ED_TOGGLE       2u

#define TD_ROUND        (1u << 18)          /* a short answer is no error */
#define TD_SETUP        (0u << 19)
#define TD_OUT          (1u << 19)
#define TD_IN           (2u << 19)
#define TD_NO_INTERRUPT (7u << 21)
#define TD_DATA0        (2u << 24)
#define TD_DATA1        (3u << 24)
#define TD_PENDING      (15u << 28)

#define CC_NONE         0u
#define CC_STALLED      4u
#define CC_UNDERRUN     9u

#define BUSES           2
#define TDS             48                  /* per endpoint; more than are ever queued at once */
#define PIPES           32
#define TD_MOST         4096u               /* whole pages from a page: never more than one boundary */

enum { LIST_CONTROL, LIST_BULK, LIST_INTERRUPT, LISTS };

#define SPEED_FULL      1
#define SPEED_LOW       2

static struct bus {
    uintptr_t op;
    int ports;
    uintptr_t head[LISTS];                  /* the first, idle descriptor of each list */
} buses[BUSES];
static int bus_count;

static struct pipe {
    int bus, list;                          /* fixed once the descriptor is in a list */
    int dev, dci, used;
    uintptr_t ed, tds;
    uintptr_t setup;
    uint32_t put, take;
    uint32_t asked[TDS], end[TDS];          /* end: the address of the buffer's last byte */
    uint8_t last[TDS];
} pipes[PIPES];
static int pipe_count;

static struct {
    int bus, address, speed;
} devs[EHCI_DEVICES];

static uint64_t now_us(void)
{
    uint64_t t, f;
    __asm__ volatile("isb; mrs %0, CNTVCT_EL0" : "=r"(t));
    __asm__ volatile("mrs %0, CNTFRQ_EL0" : "=r"(f));
    return t / (f / 1000000);
}

static void delay_ms(uint32_t ms)
{
    uint64_t end = now_us() + ms * 1000ULL;
    while (now_us() < end)
        usb_h6_poll();
}

static void barrier(void)
{
    __asm__ volatile("dsb sy" ::: "memory");
}

void ohci_h6_forget_all(void)
{
    bus_count = 0;
    pipe_count = 0;
}

static uintptr_t idle_ed(void)
{
    uintptr_t ed = usb_h6_dma(16, 16);

    if (ed)
        wr32le(ed, ED_SKIP);
    return ed;
}

int ohci_h6_add(uintptr_t op)
{
    if (bus_count >= BUSES)
        return -1;

    struct bus *b = &buses[bus_count];

    wr32le(op + INTERRUPTDISABLE, ~0u);
    wr32le(op + COMMANDSTATUS, CMD_RESET);
    uint64_t end = now_us() + 100000;
    while (rd32le(op + COMMANDSTATUS) & CMD_RESET)
        if (now_us() > end) {
            kprintf("[USB] the OHCI controller did not reset\n");
            return -1;
        }

    b->op = op;
    for (int i = 0; i < LISTS; i++)
        if (!(b->head[i] = idle_ed()))
            return -1;
    uintptr_t hcca = usb_h6_dma(256, 256);
    if (!hcca)
        return -1;
    for (int i = 0; i < 32; i++)            /* every frame the same list */
        wr32le(hcca + 4 * i, (uint32_t)b->head[LIST_INTERRUPT]);
    barrier();

    wr32le(op + HCCA, (uint32_t)hcca);
    wr32le(op + CONTROLHEAD, (uint32_t)b->head[LIST_CONTROL]);
    wr32le(op + BULKHEAD, (uint32_t)b->head[LIST_BULK]);
    /* a frame of 12000 bit times, the largest packet that fits, periodic traffic from 90 per cent */
    wr32le(op + FMINTERVAL, (0x2778u << 16) | 0x2edf);
    wr32le(op + PERIODICSTART, 0x2a2f);
    wr32le(op + CONTROL, CTL_RUNNING | CTL_PERIODIC | CTL_CONTROL | CTL_BULK | 3);
    wr32le(op + RHSTATUS, 1u << 16);        /* power to all ports */

    b->ports = rd32le(op + RHDESCRIPTORA) & 15;
    for (int p = 1; p <= b->ports; p++)
        wr32le(op + PORTSTATUS(p), PORT_PPS);
    return bus_count++;
}

int ohci_h6_ports(int bus)
{
    return bus >= 0 && bus < bus_count ? buses[bus].ports : 0;
}

uint32_t ohci_h6_port_status(int bus, int port)
{
    return rd32le(buses[bus].op + PORTSTATUS(port));
}

int ohci_h6_port_changed(int bus, int port)
{
    if (!(ohci_h6_port_status(bus, port) & PORT_CSC))
        return 0;
    wr32le(buses[bus].op + PORTSTATUS(port), PORT_CSC);        /* writing ones does things: only this one */
    return 1;
}

int ohci_h6_port_connected(int bus, int port)
{
    return ohci_h6_port_status(bus, port) & PORT_CCS;
}

int ohci_h6_port_enabled(int bus, int port)
{
    return ohci_h6_port_status(bus, port) & PORT_PES;
}

int ohci_h6_port_reset(int bus, int port)
{
    uintptr_t reg = buses[bus].op + PORTSTATUS(port);

    wr32le(reg, PORT_PRS);
    delay_ms(60);
    wr32le(reg, PORT_PRSC);
    delay_ms(20);
    uint32_t sc = rd32le(reg);
    if (!(sc & PORT_PES))
        return 0;
    return (sc & PORT_LSDA) ? SPEED_LOW : SPEED_FULL;
}

/* skip the endpoint, empty it, and give it a fresh data toggle */
static void pipe_clear(struct pipe *p)
{
    wr32le(p->ed, rd32le(p->ed) | ED_SKIP);
    barrier();
    delay_ms(2);                            /* past the frame that may still have it */
    for (int i = 0; i < TDS; i++)
        wr32le(p->tds + i * 16, 0);
    p->take = p->put;
    uint32_t at = (uint32_t)(p->tds + (p->put % TDS) * 16);
    wr32le(p->ed + 4, at);
    wr32le(p->ed + 8, at);
}

static void pipe_characteristics(struct pipe *p, int packet)
{
    uint32_t chars = devs[p->dev].address | ((p->dci >> 1) << 7) | ((uint32_t)packet << 16);

    if (devs[p->dev].speed == SPEED_LOW)
        chars |= ED_LOW;
    barrier();
    wr32le(p->ed, chars);
}

static struct pipe *pipe_find(int dev, int dci)
{
    for (int i = 0; i < pipe_count; i++)
        if (pipes[i].used && pipes[i].dev == dev && pipes[i].dci == dci)
            return &pipes[i];
    return NULL;
}

static struct pipe *pipe_new(int dev, int dci, int list)
{
    int bus = devs[dev].bus;
    struct pipe *p = pipe_find(dev, dci);

    for (int i = 0; !p && i < pipe_count; i++)
        if (!pipes[i].used && pipes[i].bus == bus && pipes[i].list == list)
            p = &pipes[i];
    if (!p) {
        if (pipe_count >= PIPES)
            return NULL;
        p = &pipes[pipe_count];
        p->ed = idle_ed();
        p->tds = usb_h6_dma(TDS * 16, 16);
        p->setup = usb_h6_dma(16, 16);
        if (!p->ed || !p->tds || !p->setup)
            return NULL;
        p->bus = bus;
        p->list = list;
        p->put = p->take = 0;
        uintptr_t head = buses[bus].head[list];
        wr32le(p->ed + 12, rd32le(head + 12));
        barrier();
        wr32le(head + 12, (uint32_t)p->ed);
        pipe_count++;
    }
    p->dev = dev;
    p->dci = dci;
    p->used = 1;
    return p;
}

int ohci_h6_device(int dev, int bus, int address, int speed, int packet0)
{
    if (dev < 0 || dev >= EHCI_DEVICES || bus < 0 || bus >= bus_count)
        return 0;
    devs[dev].bus = bus;
    devs[dev].address = address;
    devs[dev].speed = speed;

    struct pipe *p = pipe_new(dev, 1, LIST_CONTROL);
    if (!p)
        return 0;
    pipe_clear(p);
    pipe_characteristics(p, packet0);
    return 1;
}

void ohci_h6_close(int dev)
{
    for (int i = 0; i < pipe_count; i++)
        if (pipes[i].used && pipes[i].dev == dev) {
            pipe_clear(&pipes[i]);
            pipes[i].used = 0;              /* pipe_clear() left it skipped */
        }
}

int ohci_h6_open(int dev, int dci, int packet, int interrupt)
{
    struct pipe *p = pipe_new(dev, dci, interrupt ? LIST_INTERRUPT : LIST_BULK);

    if (!p)
        return 0;
    pipe_clear(p);
    /* the direction comes from the endpoint's number, the transfer descriptors say it too */
    pipe_characteristics(p, packet);
    return 1;
}

/* descriptor number at (counting on); the controller does not see it until the endpoint's end moves past it */
static void td_fill(struct pipe *p, uint32_t at, uintptr_t buffer, uint32_t length, uint32_t how, int last)
{
    uint32_t i = at % TDS;
    uintptr_t td = p->tds + i * 16;

    p->asked[i] = length;
    p->end[i] = length ? (uint32_t)(buffer + length - 1) : 0;
    p->last[i] = last;
    wr32le(td + 4, length ? (uint32_t)buffer : 0);
    wr32le(td + 8, (uint32_t)(p->tds + ((at + 1) % TDS) * 16));
    wr32le(td + 12, p->end[i]);
    wr32le(td, how | TD_NO_INTERRUPT | TD_PENDING);
}

static void td_go(struct pipe *p, uint32_t n)
{
    p->put += n;
    barrier();
    wr32le(p->ed + 4, (uint32_t)(p->tds + (p->put % TDS) * 16));
    barrier();
    if (p->list != LIST_INTERRUPT)
        wr32le(buses[p->bus].op + COMMANDSTATUS, p->list == LIST_CONTROL ? CMD_CONTROL : CMD_BULK);
}

uintptr_t ohci_h6_submit(int dev, int dci, uintptr_t buffer, uint32_t length)
{
    struct pipe *p = pipe_find(dev, dci);
    uint32_t dir = (dci & 1) ? TD_IN : TD_OUT;
    uint32_t n = length ? (length + TD_MOST - 1) / TD_MOST : 1;

    if (!p || p->put - p->take + n >= TDS)
        return 0;
    for (uint32_t k = 0; k < n; k++) {
        uint32_t part = length > TD_MOST ? TD_MOST : length;

        /* a short answer before the last one stops the endpoint, or the rest would be read into */
        td_fill(p, p->put + k, buffer, part, dir | (k == n - 1 ? TD_ROUND : 0), k == n - 1);
        buffer += part;
        length -= part;
    }
    td_go(p, n);
    return p->tds + ((p->put - 1) % TDS) * 16;
}

uintptr_t ohci_h6_control(int dev, uint64_t setup, uintptr_t buffer, uint32_t length)
{
    struct pipe *p = pipe_find(dev, 1);
    int in = (setup & 0x80) != 0;
    uint32_t n = length ? 3 : 2;

    if (!p || length > TD_MOST || p->put - p->take + n >= TDS)
        return 0;
    wr32le(p->setup, (uint32_t)setup);
    wr32le(p->setup + 4, (uint32_t)(setup >> 32));

    td_fill(p, p->put, p->setup, 8, TD_SETUP | TD_DATA0, 0);
    if (length)
        td_fill(p, p->put + 1, buffer, length, (in ? TD_IN : TD_OUT) | TD_DATA1 | TD_ROUND, 0);
    td_fill(p, p->put + n - 1, 0, 0, (length && in ? TD_OUT : TD_IN) | TD_DATA1, 1);
    td_go(p, n);
    return p->tds + ((p->put - 1) % TDS) * 16;
}

void ohci_h6_reset_pipe(int dev, int dci)
{
    struct pipe *p = pipe_find(dev, dci);

    if (p) {
        uint32_t chars = rd32le(p->ed) & ~ED_SKIP;

        pipe_clear(p);
        barrier();
        wr32le(p->ed, chars);
    }
}

/* has the transfer at the head of the ring ended? then report it */
static int pipe_poll(struct pipe *p, void (*done)(int, int, int, uintptr_t, uint32_t, uint32_t))
{
    uint32_t asked = 0, left = 0;
    int code = 1;
    uint32_t at = p->take;

    for (; at != p->put; at++) {
        uint32_t i = at % TDS;
        uintptr_t td = p->tds + i * 16;
        uint32_t cc = rd32le(td) >> 28;

        if (cc >= 14)
            return 0;                       /* not done yet */
        uint32_t next = rd32le(td + 4);     /* where the next byte would have gone; 0: all of it moved */
        uint32_t remain = next ? p->end[i] - next + 1 : 0;

        /* the setup stage is not part of the data */
        if (p->dci != 1 || at != p->take) {
            asked += p->asked[i];
            left += remain;
        }
        if (cc != CC_NONE) {
            code = cc == CC_STALLED ? 6 : cc == CC_UNDERRUN ? 13 : 4;
            break;
        }
        if (p->last[i])
            break;
    }
    if (at == p->put)
        return 0;

    uint32_t end = at;
    while (!p->last[end % TDS]) {
        end++;
        asked += p->asked[end % TDS];
        left += p->asked[end % TDS];
    }
    uintptr_t id = p->tds + (end % TDS) * 16;
    uint32_t head = rd32le(p->ed + 8);

    if (code == 4 || code == 6) {
        /* halted: all that is queued is lost, as usb_h6.c expects; the toggle starts afresh */
        uint32_t chars = rd32le(p->ed);
        pipe_clear(p);
        barrier();
        wr32le(p->ed, chars);
    } else {
        p->take = end + 1;
        if (code == 13 && (head & ED_HALTED))
            /* short before the last part: on past the rest of this transfer, the toggle kept */
            wr32le(p->ed + 8, (uint32_t)(p->tds + ((end + 1) % TDS) * 16) | (head & ED_TOGGLE));
    }
    done(p->dev, p->dci, code, id, asked, left);
    return 1;
}

void ohci_h6_poll(void (*done)(int dev, int dci, int code, uintptr_t id, uint32_t asked, uint32_t left))
{
    for (int i = 0; i < pipe_count; i++)
        for (int k = 0; k < TDS && pipes[i].used && pipes[i].take != pipes[i].put; k++)
            if (!pipe_poll(&pipes[i], done))
                break;
}
