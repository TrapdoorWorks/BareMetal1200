/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * See ehci_h6.h. Each endpoint has a queue head with a ring of transfer descriptors linked in a circle: the controller
 * stops at the first one not marked active and looks again later, so queueing is filling it in and marking it. Queue
 * heads are never taken out of the schedules; one of a device that has gone is halted and used again for the next.
 */

#include <stddef.h>
#include <stdint.h>

#include "ehci_h6.h"
#include "ohci_h6.h"
#include "support.h"

#define USBCMD          0x00
#define USBSTS          0x04
#define USBINTR         0x08
#define CTRLDSSEGMENT   0x10
#define PERIODICBASE    0x14
#define ASYNCADDR       0x18
#define CONFIGFLAG      0x40
#define PORTSC(p)       (0x44 + 4 * ((p) - 1))

#define CMD_RUN         (1u << 0)
#define CMD_RESET       (1u << 1)
#define CMD_PERIODIC    (1u << 4)
#define CMD_ASYNC       (1u << 5)
#define STS_HALTED      (1u << 12)

#define PORT_CCS        (1u << 0)
#define PORT_CSC        (1u << 1)
#define PORT_PED        (1u << 2)
#define PORT_PEDC       (1u << 3)
#define PORT_OCC        (1u << 5)
#define PORT_PR         (1u << 8)
#define PORT_PP         (1u << 12)
#define PORT_OWNER      (1u << 13)          /* the socket is the companion's until the device leaves */
#define PORT_W1C        (PORT_CSC | PORT_PEDC | PORT_OCC)

#define TERMINATE       1u
#define LINK_QH         2u

#define TOKEN_ACTIVE    (1u << 7)
#define TOKEN_HALTED    (1u << 6)
#define TOKEN_ERRORS    (7u << 3)           /* buffer, babble, transaction */
#define PID_OUT         0u
#define PID_IN          1u
#define PID_SETUP       2u

#define QH_SIZE         128
#define QTD_SIZE        64
#define QTDS            48                  /* per endpoint; more than are ever queued at once */
#define PIPES           32

#define SPEED_LOW       2
#define SPEED_HIGH      3

static struct bus {
    uintptr_t op;
    int ports;
    uintptr_t async, periodic;              /* the first queue head of each schedule */
} buses[OHCI_BUS];
static int bus_count;
static int resetting[OHCI_BUS];      /* the port being reset: a change then is our own doing */

static struct pipe {
    int bus, periodic;                      /* fixed once the queue head is in a schedule */
    int dev, dci, used;
    uintptr_t qh, qtds;
    uintptr_t setup;                        /* endpoint 0: the request's eight bytes */
    uint32_t put, take;
    uint32_t asked[QTDS];
    uint8_t last[QTDS], in[QTDS];
} pipes[PIPES];
static int pipe_count;

static struct {
    int bus, address, speed, tt_address, tt_port;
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

static int wait_bit(uintptr_t reg, uint32_t mask, uint32_t value, uint32_t ms)
{
    uint64_t end = now_us() + ms * 1000ULL;

    while ((rd32le(reg) & mask) != value)
        if (now_us() > end)
            return 0;
    return 1;
}

void ehci_h6_forget_all(void)
{
    bus_count = 0;
    pipe_count = 0;
    ohci_h6_forget_all();
    for (int i = 0; i < EHCI_DEVICES; i++)
        devs[i].bus = 0;
}

int ehci_h6_add_companion(uintptr_t regs)
{
    int bus = ohci_h6_add(regs);

    return bus < 0 ? -1 : OHCI_BUS + bus;
}

/* a queue head that is in a schedule and does nothing */
static uintptr_t idle_qh(void)
{
    uintptr_t qh = usb_h6_dma(QH_SIZE, QH_SIZE);

    if (qh) {
        wr32le(qh + 16, TERMINATE);
        wr32le(qh + 20, TERMINATE);
        wr32le(qh + 24, TOKEN_HALTED);
    }
    return qh;
}

int ehci_h6_add(uintptr_t regs)
{
    if (bus_count >= OHCI_BUS)
        return -1;

    struct bus *b = &buses[bus_count];
    uintptr_t op = regs + (rd32le(regs) & 0xff);
    int ports = rd32le(regs + 4) & 15;

    wr32le(op + USBCMD, rd32le(op + USBCMD) & ~CMD_RUN);
    wait_bit(op + USBSTS, STS_HALTED, STS_HALTED, 100);
    wr32le(op + USBCMD, CMD_RESET);
    if (!wait_bit(op + USBCMD, CMD_RESET, 0, 500)) {
        kprintf("[USB] the EHCI controller did not reset\n");
        return -1;
    }

    b->op = op;
    b->ports = ports;
    b->async = idle_qh();
    b->periodic = idle_qh();
    uintptr_t frames = usb_h6_dma(4096, 4096);
    if (!b->async || !b->periodic || !frames)
        return -1;

    wr32le(b->async, (uint32_t)b->async | LINK_QH);
    wr32le(b->async + 4, 1u << 15);                     /* the head of the circle */
    wr32le(b->periodic, TERMINATE);
    wr32le(b->periodic + 8, 0x01);
    for (int i = 0; i < 1024; i++)
        wr32le(frames + 4 * i, (uint32_t)b->periodic | LINK_QH);
    barrier();

    wr32le(op + USBINTR, 0);
    if (rd32le(regs + 8) & 1)
        wr32le(op + CTRLDSSEGMENT, 0);
    wr32le(op + PERIODICBASE, (uint32_t)frames);
    wr32le(op + ASYNCADDR, (uint32_t)b->async);
    wr32le(op + USBCMD, (8u << 16) | CMD_RUN | CMD_PERIODIC | CMD_ASYNC);
    wr32le(op + CONFIGFLAG, 1);                         /* the ports are this controller's */
    for (int p = 1; p <= ports; p++)
        wr32le(op + PORTSC(p), PORT_PP);
    return bus_count++;
}

int ehci_h6_ports(int bus)
{
    if (bus >= OHCI_BUS)
        return ohci_h6_ports(bus - OHCI_BUS);
    return bus >= 0 && bus < bus_count ? buses[bus].ports : 0;
}

uint32_t ehci_h6_state(int bus)
{
    return bus >= 0 && bus < bus_count ? rd32le(buses[bus].op + USBSTS) : 0;
}

int ehci_h6_port_changed(int bus, int port)
{
    if (bus >= OHCI_BUS)
        return ohci_h6_port_changed(bus - OHCI_BUS, port);

    uintptr_t reg = buses[bus].op + PORTSC(port);
    uint32_t sc = rd32le(reg);

    if (!(sc & PORT_CSC) || resetting[bus] == port)
        return 0;
    wr32le(reg, (sc & ~PORT_W1C) | PORT_CSC);
    return 1;
}

int ehci_h6_port_connected(int bus, int port)
{
    if (bus >= OHCI_BUS)
        return ohci_h6_port_connected(bus - OHCI_BUS, port);
    return rd32le(buses[bus].op + PORTSC(port)) & PORT_CCS;
}

int ehci_h6_port_enabled(int bus, int port)
{
    if (bus >= OHCI_BUS)
        return ohci_h6_port_enabled(bus - OHCI_BUS, port);
    return rd32le(buses[bus].op + PORTSC(port)) & PORT_PED;
}

uint32_t ehci_h6_port_status(int bus, int port)
{
    if (bus >= OHCI_BUS)
        return ohci_h6_port_status(bus - OHCI_BUS, port);
    return rd32le(buses[bus].op + PORTSC(port));
}

int ehci_h6_port_reset(int bus, int port)
{
    if (bus >= OHCI_BUS)
        return ohci_h6_port_reset(bus - OHCI_BUS, port);

    uintptr_t reg = buses[bus].op + PORTSC(port);
    uint32_t sc = rd32le(reg);

    /* a low-speed device shows itself before any reset */
    if (((sc >> 10) & 3) != 1) {
        resetting[bus] = port;
        wr32le(reg, (sc & ~(PORT_W1C | PORT_PED)) | PORT_PR);
        delay_ms(60);
        wr32le(reg, rd32le(reg) & ~(PORT_W1C | PORT_PR));
        wait_bit(reg, PORT_PR, 0, 20);
        delay_ms(20);
        /* some controllers (QEMU's) say a device left and came back */
        wr32le(reg, (rd32le(reg) & ~PORT_W1C) | PORT_CSC);
        resetting[bus] = 0;
    }
    sc = rd32le(reg);
    if (sc & PORT_PED)
        return SPEED_HIGH;
    if (sc & PORT_CCS)
        /* a slower one: the companion sees it appear, and takes it from there */
        wr32le(reg, (sc & ~PORT_W1C) | PORT_OWNER);
    return 0;
}

/* stop the queue head, empty its ring, and have it wait at the first free descriptor with a fresh data toggle */
static void pipe_clear(struct pipe *p)
{
    wr32le(p->qh + 24, TOKEN_HALTED);
    barrier();
    delay_ms(2);
    for (int i = 0; i < QTDS; i++)
        wr32le(p->qtds + i * QTD_SIZE + 8, 0);
    p->take = p->put;
    wr32le(p->qh + 16, (uint32_t)(p->qtds + (p->put % QTDS) * QTD_SIZE));
    wr32le(p->qh + 20, TERMINATE);
    barrier();
    wr32le(p->qh + 24, 0);
}

static void pipe_characteristics(struct pipe *p, int packet, int control)
{
    const int dev = p->dev;
    int speed = devs[dev].speed;
    uint32_t eps = speed == SPEED_HIGH ? 2 : speed == SPEED_LOW ? 1 : 0;
    uint32_t chars = devs[dev].address | ((p->dci >> 1) << 8) | (eps << 12) | ((uint32_t)packet << 16);
    uint32_t caps = 1u << 30;

    if (control)
        chars |= (1u << 14) | (speed != SPEED_HIGH ? 1u << 27 : 0);     /* the toggle is the descriptor's */
    if (p->periodic)
        caps |= 0x01;                                                   /* start in microframe 0 of each frame */
    if (speed != SPEED_HIGH) {
        caps |= ((uint32_t)devs[dev].tt_address << 16) | ((uint32_t)devs[dev].tt_port << 23);
        if (p->periodic)
            caps |= 0x1c00;                                             /* collect in 2, 3 and 4 */
    }
    wr32le(p->qh + 4, chars);
    wr32le(p->qh + 8, caps);
}

static struct pipe *pipe_find(int dev, int dci)
{
    for (int i = 0; i < pipe_count; i++)
        if (pipes[i].used && pipes[i].dev == dev && pipes[i].dci == dci)
            return &pipes[i];
    return NULL;
}

static struct pipe *pipe_new(int dev, int dci, int periodic)
{
    int bus = devs[dev].bus;
    struct pipe *p = pipe_find(dev, dci);

    for (int i = 0; !p && i < pipe_count; i++)
        if (!pipes[i].used && pipes[i].bus == bus && pipes[i].periodic == periodic)
            p = &pipes[i];
    if (!p) {
        if (pipe_count >= PIPES)
            return NULL;
        p = &pipes[pipe_count];
        p->qh = idle_qh();
        p->qtds = usb_h6_dma(QTDS * QTD_SIZE, 4096);
        p->setup = usb_h6_dma(32, 32);
        if (!p->qh || !p->qtds || !p->setup)
            return NULL;
        p->bus = bus;
        p->periodic = periodic;
        p->put = p->take = 0;
        for (int i = 0; i < QTDS; i++) {
            wr32le(p->qtds + i * QTD_SIZE, (uint32_t)(p->qtds + ((i + 1) % QTDS) * QTD_SIZE));
            wr32le(p->qtds + i * QTD_SIZE + 4, TERMINATE);
        }
        uintptr_t head = periodic ? buses[bus].periodic : buses[bus].async;
        wr32le(p->qh, rd32le(head));
        barrier();
        wr32le(head, (uint32_t)p->qh | LINK_QH);
        pipe_count++;
    }
    p->dev = dev;
    p->dci = dci;
    p->used = 1;
    return p;
}

int ehci_h6_device(int dev, int bus, int address, int speed, int packet0, int tt_address, int tt_port)
{
    if (dev >= 0 && dev < EHCI_DEVICES && bus >= OHCI_BUS) {
        devs[dev].bus = bus;
        return ohci_h6_device(dev, bus - OHCI_BUS, address, speed, packet0);
    }
    if (dev < 0 || dev >= EHCI_DEVICES || bus < 0 || bus >= bus_count)
        return 0;
    devs[dev].bus = bus;
    devs[dev].address = address;
    devs[dev].speed = speed;
    devs[dev].tt_address = tt_address;
    devs[dev].tt_port = tt_port;

    struct pipe *p = pipe_new(dev, 1, 0);
    if (!p)
        return 0;
    pipe_clear(p);
    pipe_characteristics(p, packet0, 1);
    return 1;
}

void ehci_h6_close(int dev)
{
    if (devs[dev].bus >= OHCI_BUS) {
        ohci_h6_close(dev);
        return;
    }
    for (int i = 0; i < pipe_count; i++)
        if (pipes[i].used && pipes[i].dev == dev) {
            pipe_clear(&pipes[i]);
            wr32le(pipes[i].qh + 24, TOKEN_HALTED);
            pipes[i].used = 0;
        }
}

int ehci_h6_open(int dev, int dci, int packet, int interrupt)
{
    if (devs[dev].bus >= OHCI_BUS)
        return ohci_h6_open(dev, dci, packet, interrupt);

    struct pipe *p = pipe_new(dev, dci, interrupt);

    if (!p)
        return 0;
    pipe_clear(p);
    pipe_characteristics(p, packet, 0);
    return 1;
}

/* fill in descriptor number at (counting on), but do not let the controller have it yet */
static void qtd_fill(struct pipe *p, uint32_t at, uintptr_t buffer, uint32_t length, uint32_t alternate, int in)
{
    uint32_t i = at % QTDS;
    uintptr_t q = p->qtds + i * QTD_SIZE;

    wr32le(q + 4, alternate);
    wr32le(q + 12, (uint32_t)buffer);
    for (int k = 1; k < 5; k++)
        wr32le(q + 12 + 4 * k, (uint32_t)((buffer & ~0xfffUL) + k * 4096UL));
    p->asked[i] = length;
    p->in[i] = in;
    p->last[i] = 0;
}

static void qtd_start(struct pipe *p, uint32_t at, uint32_t pid, int toggle)
{
    uint32_t i = at % QTDS;

    barrier();
    wr32le(p->qtds + i * QTD_SIZE + 8, TOKEN_ACTIVE | (pid << 8) | (3u << 10) | (1u << 15) |
                                       (p->asked[i] << 16) | ((uint32_t)toggle << 31));
}

/* what one descriptor can point at from here: five pages, in whole packets when more has to follow */
static uint32_t qtd_most(uintptr_t buffer, uint32_t length)
{
    uint32_t most = 5 * 4096 - (uint32_t)(buffer & 0xfff);

    return length <= most ? length : most & ~1023u;
}

uintptr_t ehci_h6_submit(int dev, int dci, uintptr_t buffer, uint32_t length)
{
    if (devs[dev].bus >= OHCI_BUS)
        return ohci_h6_submit(dev, dci, buffer, length);

    struct pipe *p = pipe_find(dev, dci);
    int in = dci & 1;
    uint32_t n = 0, rest = length;
    uintptr_t at = buffer;

    if (!p)
        return 0;
    do {
        uint32_t part = qtd_most(at, rest);
        at += part;
        rest -= part;
        n++;
    } while (rest);
    if (p->put - p->take + n >= QTDS)
        return 0;

    uint32_t after = (uint32_t)(p->qtds + ((p->put + n) % QTDS) * QTD_SIZE);
    at = buffer;
    rest = length;
    for (uint32_t k = 0; k < n; k++) {
        uint32_t part = qtd_most(at, rest);
        qtd_fill(p, p->put + k, at, part, after, in);   /* a short answer goes on to the next transfer */
        at += part;
        rest -= part;
    }
    p->last[(p->put + n - 1) % QTDS] = 1;
    /* the first one last: the controller must not run into the others before they are there */
    for (uint32_t k = n; k--;)
        qtd_start(p, p->put + k, in ? PID_IN : PID_OUT, 0);
    p->put += n;
    return p->qtds + ((p->put - 1) % QTDS) * QTD_SIZE;
}

uintptr_t ehci_h6_control(int dev, uint64_t setup, uintptr_t buffer, uint32_t length)
{
    if (devs[dev].bus >= OHCI_BUS)
        return ohci_h6_control(dev, setup, buffer, length);

    struct pipe *p = pipe_find(dev, 1);
    int in = (setup & 0x80) != 0;
    uint32_t n = length ? 3 : 2;

    if (!p || length > 4096 || p->put - p->take + n >= QTDS)
        return 0;
    wr32le(p->setup, (uint32_t)setup);
    wr32le(p->setup + 4, (uint32_t)(setup >> 32));

    uint32_t status = p->put + n - 1;
    uint32_t status_at = (uint32_t)(p->qtds + (status % QTDS) * QTD_SIZE);

    qtd_fill(p, p->put, p->setup, 8, TERMINATE, 0);
    if (length)
        qtd_fill(p, p->put + 1, buffer, length, status_at, in);     /* short data: on to the status stage */
    qtd_fill(p, status, 0, 0, TERMINATE, !(length && in));
    p->last[status % QTDS] = 1;

    qtd_start(p, status, length && in ? PID_OUT : PID_IN, 1);
    if (length)
        qtd_start(p, p->put + 1, in ? PID_IN : PID_OUT, 1);
    qtd_start(p, p->put, PID_SETUP, 0);
    p->put += n;
    return status_at;
}

void ehci_h6_reset_pipe(int dev, int dci)
{
    if (devs[dev].bus >= OHCI_BUS) {
        ohci_h6_reset_pipe(dev, dci);
        return;
    }

    struct pipe *p = pipe_find(dev, dci);

    if (p)
        pipe_clear(p);
}

/* has the transfer at the head of the ring ended? then report it */
static int pipe_poll(struct pipe *p, void (*done)(int, int, int, uintptr_t, uint32_t, uint32_t))
{
    uint32_t asked = 0, left = 0;
    int code = 1, control = p->dci == 1, ended = 0;
    uint32_t at = p->take;

    for (; at != p->put; at++) {
        uint32_t i = at % QTDS;
        uint32_t token = rd32le(p->qtds + i * QTD_SIZE + 8);

        if (ended) {
            asked += p->asked[i];
            left += p->asked[i];
            wr32le(p->qtds + i * QTD_SIZE + 8, 0);
        } else {
            if (token & TOKEN_HALTED) {
                code = (token & TOKEN_ERRORS) ? 4 : 6;
                break;
            }
            if (token & TOKEN_ACTIVE)
                return 0;
            uint32_t remain = (token >> 16) & 0x7fff;
            /* the setup stage is not part of the data */
            if (!control || at != p->take)
                asked += p->asked[i];
            left += remain;
            if (remain && p->in[i] && !control) {
                code = 13;
                ended = 1;          /* the controller has skipped the rest of this transfer */
            }
        }
        if (p->last[i])
            break;
    }
    if (at == p->put)
        return 0;

    uintptr_t id;
    if (code == 4 || code == 6) {
        /* halted: everything queued is lost, as usb_h6.c expects; the toggle starts afresh */
        while (!p->last[at % QTDS])
            at++;
        id = p->qtds + (at % QTDS) * QTD_SIZE;
        pipe_clear(p);
    } else {
        while (!p->last[at % QTDS])
            at++;
        id = p->qtds + (at % QTDS) * QTD_SIZE;
        p->take = at + 1;
    }
    done(p->dev, p->dci, code, id, asked, left);
    return 1;
}

void ehci_h6_poll(void (*done)(int dev, int dci, int code, uintptr_t id, uint32_t asked, uint32_t left))
{
    for (int i = 0; i < pipe_count; i++)
        for (int k = 0; k < QTDS && pipes[i].used && pipes[i].take != pipes[i].put; k++)
            if (!pipe_poll(&pipes[i], done))
                break;
    ohci_h6_poll(done);
}
