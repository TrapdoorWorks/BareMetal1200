/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * A small USB host driver for THE A1200: the H6's xHCI controller (in a DesignWare USB3 block), the hub behind it,
 * two EHCI controllers for the other sockets (their transfers are in ehci_h6.c),
 * the boot protocol of a keyboard and a mouse (a mouse with a wheel sends its whole reports), HID gamepads and joysticks and XInput ones (decoded by pad_h6.c), one
 * USB stick (bulk-only mass storage) and one Ethernet adapter (the transport for ecm_h6.c). No interrupts:
 * usb_h6_poll() looks for what has arrived. Each input device always has one request waiting, which the device answers
 * when something happens.
 *
 * Everything the controller reads or writes is little-endian, so all of it goes through rd32le()/wr32le(); the CPU
 * may be either way round (Emu68 is big-endian). The H6 parts follow U-Boot's phy-sun50i-usb3.c and xhci-dwc3.c.
 *
 * Not handled: plugging in or out after the start, more than one stick, isochronous transfers.
 */

#include <stddef.h>
#include <stdint.h>

#include "wifi_h6.h"
#include "kept_h6.h"
#include "perf_h6.h"
#include "queue_h6.h"
#include "support.h"
#include "usb_h6.h"
#include "ecm_h6.h"
#include "pad_h6.h"
#include "ehci_h6.h"

/* operational registers */
#define USBCMD          0x00
#define USBSTS          0x04
#define CRCR            0x18
#define DCBAAP          0x30
#define CONFIG          0x38
#define PORTSC(p)       (0x400 + 0x10 * ((p) - 1))

#define PORT_CCS        (1u << 0)
#define PORT_PED        (1u << 1)
#define PORT_PR         (1u << 4)
#define PORT_PP         (1u << 9)
#define PORT_CHANGES    (0x7fu << 17)
#define PORT_CSC        (1u << 17)
#define PORT_PRC        (1u << 21)

/* TRB types */
#define TRB_NORMAL      1
#define TRB_SETUP       2
#define TRB_DATA        3
#define TRB_STATUS      4
#define TRB_LINK        6
#define TRB_ENABLE_SLOT 9
#define TRB_ADDRESS     11
#define TRB_CONFIGURE   12
#define TRB_EVALUATE    13
#define TRB_RESET_EP    14
#define TRB_SET_DEQUEUE 16
#define EV_TRANSFER     32
#define EV_COMMAND      33
#define EV_PORT_CHANGE  34

#define CC_SUCCESS      1
#define CC_STALL        6
#define CC_SHORT        13

#define SPEED_FULL      1
#define SPEED_LOW       2
#define SPEED_HIGH      3
#define SPEED_SUPER     4

#define RING_TRBS       256
#define MAX_SLOTS       16          /* the xHCI controller's; an EHCI device gets a number above these */
#define SLOTS           (MAX_SLOTS + EHCI_DEVICES)
#define EHCI_ROOT       200         /* root_port of a device on an EHCI socket: this, plus 16 per bus, plus the port */
#define ON_EHCI(slot)   ((slot) > MAX_SLOTS)
#define EHCI_DEV(slot)  ((slot) - MAX_SLOTS - 1)
#define MAX_HID         8
#define PADS_MOST       4           /* gamepads and joysticks */
#define REPORT_MOST     128         /* bytes of an input report we take */
#define DESCRIPTOR_MOST 2048        /* of a report descriptor */
#define EVENTS_AT_ONCE  64      /* a busy network must not hold the caller up for good */

enum { HID_KEYBOARD = 1, HID_MOUSE, HID_PAD, HID_XINPUT };

struct ring {
    uintptr_t base;
    uint32_t next;
    uint32_t cycle;
};

struct device {
    int slot;
    int speed;
    int root_port;
    uint32_t route;
    int depth;
    int tt_slot, tt_port;
    int entries;                /* highest endpoint context in use */
    uintptr_t context;          /* the controller's copy */
    struct ring ep0;
    int is_hub, hub_ports;      /* set once hub() has configured it: its own ports need watching too */
};

struct hid {
    int slot, dci;
    int kind;
    int first_pad, pads;        /* which of pads[] it feeds: two for a twin adapter */
    int whole;                  /* a mouse that sends its own reports, as mouse says, and not the boot protocol's */
    struct pad mouse;
    uint32_t length;
    uintptr_t buffer;
    struct ring ring;
};

static uintptr_t op, rt, db;
static uintptr_t dma_next, dma_end;
static uintptr_t dcbaa, input, data;
static struct ring cmd, events;
static int context_size;
static int max_ports, begun;           /* begun: the xHCI controller runs */

static struct device devices[SLOTS + 1];
static struct hid hids[MAX_HID];
static int hid_count;

static struct {
    struct pad pad;
    uint16_t state;             /* of an XInput one */
} pads[PADS_MOST];
static int pad_count;
static uint8_t report_descriptor[DESCRIPTOR_MOST];

#define BULK_MOST       0x10000         /* one transfer: what one TRB can point at without crossing 64 KB */

static struct stick {
    int slot, in, out;                  /* the endpoints' context numbers; slot 0: no stick */
    struct ring in_ring, out_ring;
    uintptr_t wrapper, buffer;          /* the command and status blocks; the data */
    uint32_t sectors, tag;
    volatile int code;                  /* of the bulk transfer waited for */
    uint32_t left;
    uint32_t missing;                   /* of the last command's data */
    int interface, config;              /* their numbers, to start it again after a failure */
    int in_packet, out_packet;
    int hurried;                        /* being brought back: it is not waited for as long */
    int broke;                          /* the endpoint whose transfer failed last, 0: none did */
} stick;

/* the Ethernet adapter's endpoints; slot 0: none */
static struct net {
    int slot;
    int dci[ECM_PIPES], address[ECM_PIPES];
    struct ring ring[ECM_PIPES];
    unsigned halted;                    /* the pipes to get going again, a bit each; one at a time */
    int pipe, step;                     /* the one at work and how far it is; step 0: none */
    uintptr_t step_trb;                 /* whose completion ends the step */
} net;

static struct device *wifi;               /* a Realtek adapter, set up and waiting for wifi_h6.c */
static int wifi_chip;                     /* which of H6_WIFI_* it is */
static uint32_t wifi_setups;              /* how many times one has been: it starts from nothing each time */

/*
 * Its receive pipe: transfers for many packets are asked for at once, so that the controller goes on taking them
 * while the processor is busy (a write to the stick). One left in the adapter is lost, and the access point, getting
 * no answer, drops to its slowest rates. A packet to a transfer; they are done, and asked for again, in turn.
 */
#define WIFI_RECEIVE    4096u
#define WIFI_RECEIVES   32u
static struct wifi_pipe {
    int dci, out_pipes;
    struct ring ring;
    uintptr_t buffer[WIFI_RECEIVES];
    volatile uint32_t done;             /* transfers the controller has ended */
    uint32_t taken, asked;              /* those handed to the driver, and those asked for */
    int code[WIFI_RECEIVES];
    uint32_t left[WIFI_RECEIVES];
} air;

/* its send pipes, the first two, with a few transfers each under way at most */
#define WIFI_SENDS      8
#define WIFI_SEND_MOST  2048u
static struct wifi_out {
    int dci, address, packet;
    struct ring ring;
    uintptr_t buffer[WIFI_SENDS];
    uint32_t put;
    volatile uint32_t done, failed;
    int code;                           /* the last failure's */
} air_out[2];

/* the completion being waited for */
static uint64_t wait_trb;
static int wait_code;
static int wait_slot;
static uint32_t wait_left;

static uint32_t ehci_asked;          /* of the EHCI transfer being reported */
static int ehci_pending[EHCI_BUSES]; /* ports to look at, a bit each */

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

static void wr64(uintptr_t addr, uint64_t v)
{
    wr32le(addr, (uint32_t)v);
    wr32le(addr + 4, (uint32_t)(v >> 32));
}

static uintptr_t alloc(uint32_t size, uint32_t align)
{
    uintptr_t p = (dma_next + align - 1) & ~(uintptr_t)(align - 1);
    if (p + size > dma_end)
        return 0;
    dma_next = p + size;
    for (uint32_t i = 0; i < size; i += 4)
        wr32le(p + i, 0);
    return p;
}

uintptr_t usb_h6_dma(uint32_t size, uint32_t align)
{
    return alloc(size, align);
}

static int ring_new(struct ring *r)
{
    r->base = alloc(RING_TRBS * 16, 4096);
    r->next = 0;
    r->cycle = 1;
    return r->base != 0;
}

/* a ring that keeps its memory from the time before, if it had one */
static int ring_again(struct ring *r)
{
    if (!r->base)
        return ring_new(r);
    for (uint32_t i = 0; i < RING_TRBS; i++)
        wr32le(r->base + i * 16 + 12, 0);
    r->next = 0;
    r->cycle = 1;
    return 1;
}

/* add a TRB, and the link back to the start when the ring is full; returns the TRB's address */
static uintptr_t push(struct ring *r, uint64_t param, uint32_t status, uint32_t control)
{
    uintptr_t trb = r->base + r->next * 16;

    wr64(trb, param);
    wr32le(trb + 8, status);
    barrier();
    wr32le(trb + 12, control | r->cycle);

    if (++r->next == RING_TRBS - 1) {
        uintptr_t link = r->base + r->next * 16;
        wr64(link, r->base);
        wr32le(link + 8, 0);
        barrier();
        wr32le(link + 12, (TRB_LINK << 10) | 2 | r->cycle);
        r->next = 0;
        r->cycle ^= 1;
    }
    return trb;
}

static void doorbell(int slot, int target)
{
    if (ON_EHCI(slot))
        return;                             /* queueing was starting */
    barrier();
    wr32le(db + 4 * slot, target);
}

/* queue a transfer on an endpoint of either kind of controller; flags: the xHCI's */
static void give(int slot, int dci, struct ring *r, uintptr_t buffer, uint32_t length, uint32_t flags)
{
    if (ON_EHCI(slot))
        ehci_h6_submit(EHCI_DEV(slot), dci, buffer, length);
    else
        push(r, buffer, length, flags);
}

static void hid_queue(struct hid *h)
{
    give(h->slot, h->dci, &h->ring, h->buffer, h->length, (TRB_NORMAL << 10) | (1 << 5) | (1 << 2));
    doorbell(h->slot, h->dci);
}

__attribute__((weak)) void usb_h6_wheel(int notches)
{
    (void)notches;
}

static void hid_report(struct hid *h, uint32_t got)
{
    uint8_t r[REPORT_MOST];
    const volatile uint8_t *p = (const volatile uint8_t *)h->buffer;

    if (got > h->length)
        got = 0;
    for (uint32_t i = 0; i < got || i < 8; i++)
        r[i] = i < got ? p[i] : 0;

    if (h->kind == HID_KEYBOARD)
        usb_h6_keyboard(r);
    else if (h->kind == HID_MOUSE && h->whole) {
        int buttons, dx, dy, wheel;
        if (got && mouse_report(&h->mouse, r, got, &buttons, &dx, &dy, &wheel)) {
            usb_h6_mouse(buttons, dx, dy);
            if (wheel)
                usb_h6_wheel(wheel);
        }
    } else if (h->kind == HID_MOUSE && got >= 3)
        usb_h6_mouse(r[0] & 7, (int8_t)r[1], (int8_t)r[2]);
    else if (h->kind == HID_PAD)
        for (int i = h->first_pad; i < h->first_pad + h->pads; i++)
            usb_h6_pad(i, pad_report(&pads[i].pad, r, got));
    else if (h->kind == HID_XINPUT && pad_x360_report(r, got, &pads[h->first_pad].state))
        usb_h6_pad(h->first_pad, pads[h->first_pad].state);
}

static const char *hid_name(int kind)
{
    return kind == HID_KEYBOARD ? "keyboard" : kind == HID_MOUSE ? "mouse" : "gamepad";
}

/*
 * Getting a halted endpoint of the adapter going again, one step at each completion: nothing here may wait, as this
 * runs inside usb_h6_poll(). The steps: 1 reset the endpoint, 2 a new dequeue pointer, 3 CLEAR_FEATURE(ENDPOINT_HALT);
 * when the adapter refuses that, endpoint 0 is halted too: 4 and 5 do the first two for it.
 */
static void net_recover_end(int ok);

static void net_recover_next(void)
{
    struct device *d = &devices[net.slot];
    int dci = net.step < 3 ? net.dci[net.pipe] : 1;
    struct ring *r = net.step < 3 ? &net.ring[net.pipe] : &d->ep0;
    uint32_t ep = ((uint32_t)net.slot << 24) | ((uint32_t)dci << 16);

    if (ON_EHCI(net.slot)) {
        /* no commands to wait for: what steps 1 and 2 (and 4 and 5) do is done at once */
        if (net.step == 0) {
            ehci_h6_reset_pipe(EHCI_DEV(net.slot), dci);
            net.step = 3;
            net.step_trb = ehci_h6_control(EHCI_DEV(net.slot), 0x02 | (1 << 8) | ((uint64_t)net.address[net.pipe] << 32), 0, 0);
        } else {
            ehci_h6_reset_pipe(EHCI_DEV(net.slot), 1);
            net_recover_end(1);
        }
        return;
    }
    switch (++net.step) {
    case 1:
    case 4:
        net.step_trb = push(&cmd, 0, 0, (TRB_RESET_EP << 10) | ep);
        doorbell(0, 0);
        break;
    case 2:
    case 5:
        net.step_trb = push(&cmd, (r->base + r->next * 16) | r->cycle, 0, (TRB_SET_DEQUEUE << 10) | ep);
        doorbell(0, 0);
        break;
    case 3:
        push(&d->ep0, 0x02 | (1 << 8) | ((uint64_t)net.address[net.pipe] << 32), 8, (TRB_SETUP << 10) | (1 << 6));
        net.step_trb = push(&d->ep0, 0, 0, (TRB_STATUS << 10) | (1 << 5) | (1 << 16));
        doorbell(net.slot, 1);
        break;
    }
}

static void net_recover_start(void)
{
    for (int p = 0; p < ECM_PIPES && !net.step; p++)
        if (net.halted & (1u << p)) {
            net.pipe = p;
            net_recover_next();
        }
}

static void net_recover_end(int ok)
{
    net.step = 0;
    net.halted &= ~(1u << net.pipe);
    ecm_h6_recovered(net.pipe, ok);
    net_recover_start();
}

/* an event that is the adapter's: 1 when it was */
static int net_event(int type, int code, int slot, int dci, uint64_t param, uint32_t status)
{
    if (type == EV_COMMAND) {
        if (!net.step || net.step == 3 || param != net.step_trb)
            return 0;
        if (code != CC_SUCCESS) {
            kprintf("[USB] network adapter, step %d of a recovery failed, code %d\n", net.step, code);
            net_recover_end(0);
        } else if (net.step == 5) {
            net_recover_end(1);
        } else {
            net_recover_next();
        }
        return 1;
    }
    if (type != EV_TRANSFER || slot != net.slot)
        return 0;

    if (dci == 1) {
        /* the adapter's endpoint 0 is only used while it is set up, and by step 3 */
        if (net.step != 3 || (param != net.step_trb && code == CC_SUCCESS))
            return 0;
        if (code == CC_SUCCESS)
            net_recover_end(1);
        else
            net_recover_next();         /* go on: if it stays halted, the next failure says so */
        return 1;
    }
    for (int p = 0; p < ECM_PIPES; p++)
        if (net.dci[p] == dci) {
            /* the TRB that ended says how much was asked for, the event how much is left */
            uintptr_t trb = (uintptr_t)param, ring = net.ring[p].base;
            uint32_t asked = trb >= ring && trb < ring + RING_TRBS * 16 ? rd32le(trb + 8) & 0x1ffff : 0;
            uint32_t left = status & 0xffffff;
            if (ON_EHCI(slot))
                asked = ehci_asked;
            int ok = code == CC_SUCCESS || code == CC_SHORT;

            if (!ok)
                kprintf("[USB] network adapter, transfer code %d\n", code);
            ecm_h6_complete(p, ok, left <= asked ? asked - left : 0);
            return 1;
        }
    return 0;
}

static void port_changed(int p);
static volatile uint32_t port_pending;          /* one bit per root port: noticed by usb_h6_poll(), not yet serviced */

/* something a controller says has happened, in the xHCI's terms */
static void event(int type, int code, int slot, int dci, uint64_t param, uint32_t status)
{
    if (net.slot && net_event(type, code, slot, dci, param, status))
        return;

    if (type == EV_TRANSFER) {
        struct hid *h = NULL;
        for (int i = 0; i < hid_count; i++)
            if (hids[i].slot == slot && hids[i].dci == dci)
                h = &hids[i];
        if (h) {
            /* after an error the endpoint stays halted: leave that device alone */
            if (code == CC_SUCCESS || code == CC_SHORT) {
                hid_report(h, h->length - (status & 0xffffff));
                hid_queue(h);
            } else {
                kprintf("[USB] %s stopped, code %d\n", hid_name(h->kind), code);
                /* nothing it held stays held */
                for (int i = h->first_pad; i < h->first_pad + h->pads; i++)
                    usb_h6_pad(i, 0);
            }
            return;
        }
    }

    if (type == EV_TRANSFER && wifi && slot == wifi->slot && dci == air.dci) {
        air.left[air.done % WIFI_RECEIVES] = status & 0xffffff;
        air.code[air.done % WIFI_RECEIVES] = code;
        air.done++;
        return;
    }

    if (type == EV_TRANSFER && wifi && slot == wifi->slot && (dci == air_out[0].dci || dci == air_out[1].dci)) {
        struct wifi_out *o = &air_out[dci == air_out[0].dci ? 0 : 1];
        if (code != CC_SUCCESS) {
            o->failed++;
            o->code = code;
        }
        o->done++;
        return;
    }

    if (type == EV_TRANSFER && stick.slot && slot == stick.slot && (dci == stick.in || dci == stick.out)) {
        stick.left = status & 0xffffff;
        stick.code = code;
        return;
    }

    if (type == EV_TRANSFER && slot == wait_slot && dci == 1) {
        /* a short data stage reports first; the transfer ends with the status stage */
        if (param == wait_trb || (code != CC_SUCCESS && code != CC_SHORT))
            wait_code = code;
        else
            wait_left = status & 0xffffff;
    } else if (type == EV_COMMAND && param == wait_trb) {
        wait_code = code;
        wait_slot = slot;
    }
}

static void ehci_done(int dev, int dci, int code, uintptr_t id, uint32_t asked, uint32_t left)
{
    ehci_asked = asked;
    event(EV_TRANSFER, code, MAX_SLOTS + 1 + dev, dci, id, left);
}

void usb_h6_poll(void)
{
    static int busy;

    if (!events.base || busy)
        return;
    busy = 1;

    /* the event ring alone is not trusted for a live change: some real silicon never posts one for a port whose
       disconnect was never acknowledged in software, even with the interrupter armed. Reading PORTSC directly is
       what the boot-time scan always relied on, so it is read the same way on every call, not just once at boot. */
    for (int p = 1; p <= max_ports; p++) {
        uint32_t sc = rd32le(op + PORTSC(p));
        if (sc & PORT_CSC) {
            wr32le(op + PORTSC(p), PORT_PP | (sc & PORT_CHANGES));
            if (p <= 32)
                port_pending |= 1u << (p - 1);
        }
    }

    for (int budget = EVENTS_AT_ONCE; budget; budget--) {
        uintptr_t trb = events.base + events.next * 16;
        uint32_t control = rd32le(trb + 12);

        if ((control & 1) != events.cycle)
            break;
        barrier();

        uint64_t param = rd32le(trb) | ((uint64_t)rd32le(trb + 4) << 32);
        uint32_t status = rd32le(trb + 8);
        int type = (control >> 10) & 0x3f;
        int code = status >> 24;
        int slot = control >> 24;
        int dci = (control >> 16) & 0x1f;

        if (++events.next == RING_TRBS) {
            events.next = 0;
            events.cycle ^= 1;
        }
        wr64(rt + 0x38, (events.base + events.next * 16) | 8);

        if (type == EV_PORT_CHANGE) {
            /* not serviced here: bringing a new device up waits on usb_h6_poll() in turn, which would deadlock
               if called while already inside it */
            int p = (int)((param >> 24) & 0xff);
            if (p >= 1 && p <= 32)
                port_pending |= 1u << (p - 1);
            continue;
        }

        event(type, code, slot, dci, param, status);
    }
    if (ehci_h6_ports(0) || ehci_h6_ports(OHCI_BUS)) {
        static uint64_t looked;

        ehci_h6_poll(ehci_done);
        /* their ports' registers ten times a second is plenty, and every look costs a read from the controller */
        if (now_us() - looked >= 100000) {
            looked = now_us();
            for (int b = 0; b < EHCI_BUSES; b++)
                for (int p = 1; p <= ehci_h6_ports(b); p++)
                    if (ehci_h6_port_changed(b, p)) {
                        kprintf("[USB] %s socket %d changed, port %08x\n", b < OHCI_BUS ? "EHCI" : "OHCI", b % 2 + 1,
                                ehci_h6_port_status(b, p));
                        ehci_pending[b] |= 1 << (p - 1);
                    }
        }
    }
    ecm_h6_service();
    wr32le(rt + 0x20, 2 | 1);                       /* IE stays on; IP (write-1-to-clear) so the interrupter does
                                                        not think one is still waiting to be answered */
    busy = 0;
}

static void ehci_changed(int bus, int p);

void usb_h6_service_ports(void)
{
    uint32_t pending = port_pending;

    port_pending &= ~pending;
    for (int p = 1; pending; p++, pending >>= 1)
        if (pending & 1)
            port_changed(p);
    for (int b = 0; b < EHCI_BUSES; b++) {
        int ports = ehci_pending[b];

        ehci_pending[b] = 0;
        for (int p = 1; ports; p++, ports >>= 1)
            if (ports & 1)
                ehci_changed(b, p);
    }
}

static int wait_done(uint32_t ms)
{
    uint64_t end = now_us() + ms * 1000ULL;

    while (!wait_code && now_us() < end)
        usb_h6_poll();
    return wait_code;
}

static int ehci_command(int type, int slot, int dci);

/* returns the completion code, 0 for none; *slot gets the slot of an Enable Slot */
static int command(uint64_t param, uint32_t control, int *slot)
{
    if (ON_EHCI((int)(control >> 24)))
        return ehci_command((control >> 10) & 0x3f, control >> 24, (control >> 16) & 0x1f);

    wait_code = 0;
    wait_trb = push(&cmd, param, 0, control);
    doorbell(0, 0);
    int code = wait_done(1000);
    if (slot)
        *slot = wait_slot;
    return code;
}

/* a control transfer to endpoint 0; returns the bytes moved, or -1 */
static int control(struct device *d, int reqtype, int request, int value, int index, int length)
{
    uint64_t setup = (uint64_t)reqtype | ((uint64_t)request << 8) | ((uint64_t)value << 16) |
                     ((uint64_t)index << 32) | ((uint64_t)length << 48);
    int in = reqtype & 0x80;

    wait_code = 0;
    wait_left = 0;
    wait_slot = d->slot;
    if (ON_EHCI(d->slot)) {
        wait_trb = ehci_h6_control(EHCI_DEV(d->slot), setup, data, length);
        if (!wait_trb)
            return -1;
        goto wait;
    }
    push(&d->ep0, setup, 8, (TRB_SETUP << 10) | (1 << 6) | ((length ? (in ? 3 : 2) : 0) << 16));
    if (length)
        push(&d->ep0, data, length, (TRB_DATA << 10) | (1 << 2) | ((in ? 1 : 0) << 16));
    wait_trb = push(&d->ep0, 0, 0, (TRB_STATUS << 10) | (1 << 5) | ((length && in ? 0 : 1) << 16));
    doorbell(d->slot, 1);

wait:;
    int code = wait_done(1000);
    if (code == CC_SUCCESS || code == CC_SHORT)
        return length - wait_left;

    if (code == CC_STALL) {
        /* the request is not supported: get the endpoint going again */
        uint32_t ep = ((uint32_t)d->slot << 24) | (1 << 16);
        command(0, (TRB_RESET_EP << 10) | ep, NULL);
        command((d->ep0.base + d->ep0.next * 16) | d->ep0.cycle, (TRB_SET_DEQUEUE << 10) | ep, NULL);
    }
    return -1;
}

static uint8_t data8(int i)
{
    return ((volatile uint8_t *)data)[i];
}

/* the input context: index 0 is the control context, 1 the slot, 1 + dci an endpoint */
static uintptr_t input_context(int index)
{
    return input + index * context_size;
}

static void input_clear(uint32_t add)
{
    for (int i = 0; i < 33 * context_size; i += 4)
        wr32le(input + i, 0);
    wr32le(input_context(0) + 4, add);
}

static void slot_context(const struct device *d, int hub_ports, int ttt)
{
    uintptr_t s = input_context(1);

    wr32le(s, d->route | (d->speed << 20) | ((hub_ports ? 1u : 0) << 26) | ((uint32_t)d->entries << 27));
    wr32le(s + 4, ((uint32_t)d->root_port << 16) | ((uint32_t)hub_ports << 24));
    wr32le(s + 8, d->tt_slot | (d->tt_port << 8) | (ttt << 16));
}

static void endpoint_context(int dci, int type, int max_packet, int interval, const struct ring *r, int average)
{
    uintptr_t e = input_context(1 + dci);

    wr32le(e, interval << 16);
    wr32le(e + 4, (3 << 1) | (type << 3) | ((uint32_t)max_packet << 16));
    wr64(e + 8, (r->base + r->next * 16) | r->cycle);
    wr32le(e + 16, average | (type == 7 ? (uint32_t)max_packet << 16 : 0));
}

/* what an xHCI command would do, for a device on an EHCI socket: the input context says which endpoints */
static int ehci_command(int type, int slot, int dci)
{
    if (type == TRB_RESET_EP)
        ehci_h6_reset_pipe(EHCI_DEV(slot), dci);
    if (type != TRB_CONFIGURE)
        return CC_SUCCESS;

    uint32_t add = rd32le(input_context(0) + 4);
    for (int i = 2; i < 32; i++)
        if (add & (1u << i)) {
            uint32_t v = rd32le(input_context(1 + i) + 4);
            if (!ehci_h6_open(EHCI_DEV(slot), i, v >> 16, ((v >> 3) & 7) == 7))
                return 0;
        }
    return CC_SUCCESS;
}

static int interval_of(int speed, int interval)
{
    if (speed >= SPEED_HIGH)
        return interval > 0 && interval <= 16 ? interval - 1 : 3;

    /* full and low speed give milliseconds; the controller wants a power of two of 125 us */
    int n = 3;
    while (n < 10 && (1 << (n + 1)) <= interval * 8)
        n++;
    return n;
}

static void enumerate(int root_port, int speed, uint32_t route, int depth, int tt_slot, int tt_port);

/* a hub port just found with something on it, whether at the hub's own first scan or found again later: reset it
   and enumerate whatever answers */
static void hub_port_connected(struct device *d, int p)
{
    control(d, 0x23, 1, 16, p, 0);
    delay_ms(100);

    control(d, 0x23, 3, 4, p, 0);               /* reset */
    int status = 0;
    for (int i = 0; i < 50; i++) {
        delay_ms(10);
        if (control(d, 0xa3, 0, 0, p, 4) != 4)
            break;
        status = data8(0) | (data8(1) << 8);
        if (data8(2) & 0x10)
            break;
    }
    control(d, 0x23, 1, 20, p, 0);
    if (!(status & 2)) {
        kprintf("[USB] hub port %d did not come up\n", p);
        return;
    }
    delay_ms(50);

    int speed = (status & 0x200) ? SPEED_LOW : (status & 0x400) ? SPEED_HIGH : SPEED_FULL;
    int slow = speed != SPEED_HIGH && d->speed == SPEED_HIGH;

    if (d->depth < 5)
        enumerate(d->root_port, speed, d->route | ((uint32_t)p << (4 * d->depth)), d->depth + 1,
                  slow ? d->slot : d->tt_slot, slow ? p : d->tt_port);
}

/* a hub port that no longer answers: whatever was under it, however deep its own hub tree went, is gone with it */
static void hub_port_gone(struct device *hubdev, int p)
{
    uint32_t prefix = hubdev->route | ((uint32_t)p << (4 * hubdev->depth));
    uint32_t mask = (1u << (4 * (hubdev->depth + 1))) - 1;

    for (int slot = 1; slot <= SLOTS; slot++)
        if (devices[slot].slot && devices[slot].root_port == hubdev->root_port &&
            devices[slot].depth > hubdev->depth && (devices[slot].route & mask) == prefix) {
            if (wifi && wifi->slot == slot)
                wifi = 0;
            if (stick.slot == slot)
                stick.slot = 0;
            if (net.slot == slot) {
                net.slot = 0;
                ecm_h6_reset();          /* its own "present" flag must clear too, or a new one is refused */
            }
            for (int i = 0; i < hid_count; i++)
                if (hids[i].slot == slot) {
                    for (int k = hids[i].first_pad; k < hids[i].first_pad + hids[i].pads; k++)
                        usb_h6_pad(k, 0);
                    hids[i].slot = 0;          /* or the next device given this number is taken for it */
                }
            if (ON_EHCI(slot))
                ehci_h6_close(EHCI_DEV(slot));
            devices[slot].slot = 0;
        }
}

static void hub(struct device *d)
{
    int type = d->speed == SPEED_SUPER ? 0x2a : 0x29;

    if (control(d, 0xa0, 6, type << 8, 0, 8) < 6)
        return;

    int ports = data8(2);
    int ttt = d->speed == SPEED_HIGH ? (data8(3) >> 5) & 3 : 0;
    int power_delay = data8(5) * 2;

    kprintf("[USB] hub with %d ports\n", ports);
    if (ports > 15)
        ports = 15;

    input_clear(1);
    slot_context(d, ports, ttt);
    if (command(input, (TRB_CONFIGURE << 10) | ((uint32_t)d->slot << 24), NULL) != CC_SUCCESS) {
        kprintf("[USB] the controller did not accept the hub\n");
        return;
    }
    if (d->speed == SPEED_SUPER)
        control(d, 0x20, 12, d->depth, 0, 0);

    for (int p = 1; p <= ports; p++)
        control(d, 0x23, 3, 8, p, 0);               /* power */
    delay_ms(power_delay + 200);

    d->is_hub = 1;
    d->hub_ports = ports;
    for (int p = 1; p <= ports; p++) {
        usb_h6_found();
        /* a device may take a while to appear; do not wait long for an empty socket */
        if (control(d, 0xa3, 0, 0, p, 4) != 4 || !(data8(0) & 1))
            continue;
        hub_port_connected(d, p);
    }
}

/* the board's sockets sit behind a hub (see the file header): hub() above only ever looked at its ports once, when
   the hub itself was first enumerated, so this is what actually notices a stick that came or went afterward. A
   hub's own status-change pipe needs a periodic interrupt transfer we do not have queued, so its ports are asked
   for directly instead, a few times a second rather than one that never comes. Never called from usb_h6_poll():
   like hub() itself, it waits on a control transfer completing, which waits on usb_h6_poll() in its own turn. */
void usb_h6_service_hubs(void)
{
    static uint64_t last;
    uint64_t now = now_us();

    if (now - last < 250000)
        return;
    last = now;

    for (int s = 1; s <= SLOTS; s++) {
        struct device *d = &devices[s];

        if (!d->slot || !d->is_hub)
            continue;
        for (int p = 1; p <= d->hub_ports; p++) {
            if (control(d, 0xa3, 0, 0, p, 4) != 4)
                continue;
            int status = data8(0) | (data8(1) << 8);
            int change = data8(2) | (data8(3) << 8);

            if (!(change & 1))
                continue;
            control(d, 0x23, 1, 16, p, 0);          /* CLEAR_FEATURE(C_PORT_CONNECTION) */
            if (status & 1) {
                kprintf("[USB] hub port %d, something plugged in\n", p);
                hub_port_connected(d, p);
            } else {
                hub_port_gone(d, p);
            }
        }
    }
}

struct interface {
    int kind, number, address, max_packet, interval;
    int report;                 /* the length of its report descriptor */
};

/* what an interface's reports are, into report_descriptor: its length, or 0 */
static int descriptor_of(struct device *d, const struct interface *f)
{
    int asked = f->report > 0 && f->report <= DESCRIPTOR_MOST ? f->report : DESCRIPTOR_MOST;
    int got = control(d, 0x81, 6, 0x2200, f->number, asked);

    if (got <= 0 || got > asked)
        return 0;
    for (int i = 0; i < got; i++)
        report_descriptor[i] = data8(i);
    return got;
}

/* a transfer ends with a short packet or when it is full: full must mean one whole report */
static uint32_t transfer_of(const struct interface *f, uint32_t bytes)
{
    uint32_t packet = f->max_packet, want = bytes > packet ? bytes : packet;

    want = (want + packet - 1) / packet * packet;
    while (want > REPORT_MOST)
        want -= packet;
    return want;
}

/*
 * A HID interface that is no boot keyboard or mouse: read what its reports are. Returns how many gamepads or joysticks
 * it has (kept from pads[pad_count] on), and in *length how long a transfer to ask for.
 */
static int pads_of(struct device *d, const struct interface *f, uint16_t vendor, uint16_t product, uint32_t *length)
{
    int got = descriptor_of(d, f), n = 0;

    while (n < 2 && pad_count + n < PADS_MOST && pad_parse(&pads[pad_count + n].pad, report_descriptor, got, n)) {
        pad_map_device(&pads[pad_count + n].pad, vendor, product);
        n++;
    }
    if (n)
        *length = transfer_of(f, pads[pad_count].pad.bytes);
    return n;
}

static void interface_start(struct device *d, const struct interface *f, uint16_t vendor, uint16_t product)
{
    int dci = 2 * (f->address & 15) + 1;
    int number = f->number, max_packet = f->max_packet;
    int keyboard = f->kind == HID_KEYBOARD, boot = keyboard || f->kind == HID_MOUSE;
    uint32_t length = max_packet;
    int n = 0;

    if (hid_count >= MAX_HID || max_packet < 1 || max_packet > 64)
        return;
    struct hid *h = &hids[hid_count];
    h->whole = 0;
    if (f->kind == HID_MOUSE) {
        int got = descriptor_of(d, f);
        h->whole = got && mouse_parse(&h->mouse, report_descriptor, got) && h->mouse.bytes <= REPORT_MOST;
        if (h->whole)
            length = transfer_of(f, h->mouse.bytes);
    } else if (f->kind == HID_PAD)
        n = pads_of(d, f, vendor, product, &length);
    else if (f->kind == HID_XINPUT && pad_count < PADS_MOST) {
        pads[pad_count].state = 0;
        n = 1;
    }
    if (!boot && !n)
        return;

    h->slot = d->slot;
    h->dci = dci;
    h->kind = f->kind;
    h->first_pad = pad_count;
    h->pads = n;
    h->length = length;
    h->buffer = alloc(REPORT_MOST, REPORT_MOST);
    if (!h->buffer || !ring_new(&h->ring))
        return;

    if (dci > d->entries)
        d->entries = dci;
    input_clear(1 | (1u << dci));
    slot_context(d, 0, 0);
    endpoint_context(dci, 7, max_packet, interval_of(d->speed, f->interval), &h->ring, max_packet);
    if (command(input, (TRB_CONFIGURE << 10) | ((uint32_t)d->slot << 24), NULL) != CC_SUCCESS)
        return;

    if (boot)
        control(d, 0x21, 11, h->whole, number, 0);  /* the boot protocol, or its own reports */
    if (f->kind != HID_XINPUT)
        control(d, 0x21, 10, 0, number, 0);         /* report only when something changes; some refuse */

    /* what is down already: a key held since before now would otherwise not be heard of */
    if (keyboard && control(d, 0xa1, 1, 0x100, number, 8) >= 1) {
        uint8_t r[8];

        for (int i = 0; i < 8; i++)
            r[i] = data8(i);
        usb_h6_keyboard(r);
    }

    kprintf("[USB] %s ready%s\n", hid_name(f->kind), h->whole ? ", with a wheel" : "");
    pad_count += n;
    hid_count++;
    hid_queue(h);
}

/* ---- the stick: a command wrapper out, the data, a status wrapper back --------------------------------------- */

/* after a stall the endpoint is halted, on both sides */
static void bulk_recover(struct device *d, int dci, struct ring *r, int address)
{
    uint32_t ep = ((uint32_t)d->slot << 24) | (dci << 16);

    command(0, (TRB_RESET_EP << 10) | ep, NULL);
    command((r->base + r->next * 16) | r->cycle, (TRB_SET_DEQUEUE << 10) | ep, NULL);
    control(d, 0x02, 1, 0, address, 0);             /* CLEAR_FEATURE(ENDPOINT_HALT) */
}

#ifdef USB_FAULTS
int usb_h6_fault(int reset);                    /* usbtest/main.c: is this one to fail? */
#else
#define usb_h6_fault(reset) 0
#endif

/* one transfer on a bulk endpoint; returns the completion code, 0 for none */
static int bulk(int dci, struct ring *r, uintptr_t buffer, uint32_t length)
{
    stick.code = 0;
    stick.left = 0;
    if (usb_h6_fault(0))
        return stick.code = 4;
    give(stick.slot, dci, r, buffer, length, (TRB_NORMAL << 10) | (1 << 5) | (1 << 2));
    doorbell(stick.slot, dci);

    uint64_t end = now_us() + (stick.hurried ? 3000000 : 30000000);     /* a stick may sit on a write for many seconds */
    while (!stick.code && now_us() < end)
        usb_h6_poll();
    return stick.code;
}

/*
 * One try at a SCSI command to the stick, with its data in stick.buffer. Returns 0 when the stick says it did it, 1 when
 * it says it failed, -1 when the exchange itself broke
 */
static int exchange(const uint8_t *cdb, int cdb_length, uint32_t length, int in)
{
    struct device *d = &devices[stick.slot];
    uint32_t tag = ++stick.tag;
    int code;

    wr32le(stick.wrapper, 0x43425355);              /* "USBC" */
    wr32le(stick.wrapper + 4, tag);
    wr32le(stick.wrapper + 8, length);
    for (int i = 12; i < 32; i += 4)
        wr32le(stick.wrapper + i, 0);
    volatile uint8_t *w = (volatile uint8_t *)stick.wrapper;
    w[12] = in ? 0x80 : 0;
    w[14] = cdb_length;
    for (int i = 0; i < cdb_length; i++)
        w[15 + i] = cdb[i];
    barrier();

    stick.broke = stick.out;
    code = bulk(stick.out, &stick.out_ring, stick.wrapper, 31);
    if (code != CC_SUCCESS)
        goto broken;

    uint32_t short_by = 0;

    if (length) {
        int dci = in ? stick.in : stick.out;
        struct ring *r = in ? &stick.in_ring : &stick.out_ring;
        stick.broke = dci;
        code = bulk(dci, r, stick.buffer, length);
        short_by = code == CC_STALL ? length : stick.left;
        if (code == CC_STALL)
            bulk_recover(d, dci, r, (dci >> 1) | (dci & 1 ? 0x80 : 0));
        else if (code != CC_SUCCESS && code != CC_SHORT)
            goto broken;
    }

    uintptr_t status = stick.wrapper + 64;
    wr32le(status, 0);
    stick.broke = stick.in;
    code = bulk(stick.in, &stick.in_ring, status, 13);
    if (code == CC_STALL) {
        bulk_recover(d, stick.in, &stick.in_ring, (stick.in >> 1) | 0x80);
        code = bulk(stick.in, &stick.in_ring, status, 13);
    }
    if (code != CC_SUCCESS)
        goto broken;
    stick.broke = 0;
    if (stick.left || rd32le(status) != 0x53425355 || rd32le(status + 4) != tag)
        goto broken;
    int result = ((volatile uint8_t *)status)[12];
    if (result > 1)
        goto broken;                                /* the stick has lost its place */
    stick.missing = short_by ? short_by : rd32le(status + 8);
    return result;

broken:
    kprintf("[USB] the stick failed: command %02x, %d bytes, pipe %d, code %d\n", cdb[0], (int)length, stick.broke, code);
    return -1;
}

/* the stick's socket, when it is straight in an EHCI one */
static int stick_socket(const struct device *d, int *bus, int *port)
{
    if (!ON_EHCI(d->slot) || d->depth)
        return 0;
    *bus = (d->root_port - EHCI_ROOT) / 16;
    *port = (d->root_port - EHCI_ROOT) % 16;
    return *bus < OHCI_BUS;
}

/* has it been pulled out, or out and back in? Then it may be another one, and is not to be gone on with */
static int stick_left(const struct device *d)
{
    int bus, port;

    return stick_socket(d, &bus, &port) &&
           (!ehci_h6_port_connected(bus, port) || (ehci_pending[bus] & (1 << (port - 1))));
}

/* the transport's own reset, which has the stick wait for a new command: 1 when it took it */
static int stick_soft_reset(struct device *d)
{
    if (usb_h6_fault(1) || control(d, 0x21, 0xff, 0, stick.interface, 0) < 0)
        return 0;
    if (ON_EHCI(d->slot)) {                         /* both pipes start afresh here, so they do there */
        bulk_recover(d, stick.in, &stick.in_ring, (stick.in >> 1) | 0x80);
        bulk_recover(d, stick.out, &stick.out_ring, stick.out >> 1);
    } else if (stick.broke) {
        bulk_recover(d, stick.broke, stick.broke == stick.in ? &stick.in_ring : &stick.out_ring,
                     (stick.broke >> 1) | (stick.broke & 1 ? 0x80 : 0));
    }
    return 1;
}

/* its socket's reset, after which it has to be given its address and set up again */
static int stick_hard_reset(struct device *d)
{
    int bus, port, dev = EHCI_DEV(d->slot);

    if (!stick_socket(d, &bus, &port))
        return 0;
    ehci_h6_reset_pipe(dev, stick.in);
    ehci_h6_reset_pipe(dev, stick.out);
    if (ehci_h6_port_reset(bus, port) != SPEED_HIGH)
        return 0;
    if (!ehci_h6_device(dev, bus, 0, d->speed, 64, 0, 0) || control(d, 0x00, 5, dev + 1, 0, 0) < 0)
        return 0;
    delay_ms(10);
    return ehci_h6_device(dev, bus, dev + 1, d->speed, 64, 0, 0) && control(d, 0x00, 9, stick.config, 0, 0) >= 0 &&
           ehci_h6_open(dev, stick.in, stick.in_packet, 0) && ehci_h6_open(dev, stick.out, stick.out_packet, 0);
}

#define SENSE       18

/* after a reset a stick first says that there was one */
static int stick_settle(void)
{
    static const uint8_t ready[6] = { 0x00 }, sense[6] = { 0x03, 0, 0, 0, SENSE, 0 };

    for (int i = 0; i < 30; i++) {
        int result = exchange(ready, 6, 0, 0);
        if (result <= 0)
            return !result;
        if (exchange(sense, 6, SENSE, 1) < 0)
            return 0;
        delay_ms(50);
    }
    return 0;
}

/*
 * A SCSI command to the stick. When the exchange breaks, the stick is reset and asked again: reading or writing the same
 * sectors twice does no harm. Only when that does not help either is it given up, until it is plugged in again.
 * 0 and 1 as for exchange(), -1: given up
 */
#define STICK_TRIES 4

static int scsi(const uint8_t *cdb, int cdb_length, uint32_t length, int in)
{
    struct device *d = &devices[stick.slot];
    int bus, port;

    if (!stick.slot)
        return -1;
    for (int try = 1; ; try++) {
        int result = exchange(cdb, cdb_length, length, in);
        if (result >= 0)
            return result;
        /* a transfer that never ended cannot be taken back from the xHCI controller here */
        int lost = !ON_EHCI(d->slot) && stick.broke && !stick.code;
        int back = 0;
        uint8_t kept[SENSE];                        /* of what is to be written: the sense data goes there too */

        if (stick_socket(d, &bus, &port))
            kprintf("[USB] socket %d: port %08x, controller %08x\n", bus % 2 + 1, ehci_h6_port_status(bus, port),
                    ehci_h6_state(bus));
        for (int i = 0; i < SENSE; i++)
            kept[i] = ((volatile uint8_t *)stick.buffer)[i];
        stick.hurried = 1;
        if (!lost && try < STICK_TRIES && !stick_left(d)) {
            back = try == 1 && stick_soft_reset(d) && stick_settle();
            if (!back && !stick_left(d))
                back = (stick_hard_reset(d) || (!ON_EHCI(d->slot) && stick_soft_reset(d))) && stick_settle();
        }
        stick.hurried = 0;
        if (!back || stick_left(d))
            break;
        kprintf("[USB] the stick is back\n");
        for (int i = 0; i < SENSE; i++)
            ((volatile uint8_t *)stick.buffer)[i] = kept[i];
    }
    kprintf("[USB] the stick stopped answering\n");
    stick.slot = 0;
    return -1;
}

static uint32_t big32(const volatile uint8_t *p)
{
    return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
}

/* wait until the stick is ready, and ask how large it is */
static void stick_ready(void)
{
    static const uint8_t ready[6] = { 0x00 }, sense[6] = { 0x03, 0, 0, 0, 18, 0 }, capacity[10] = { 0x25 };
    int result = 1;

    for (int i = 0; i < 50 && result > 0; i++) {
        result = scsi(ready, 6, 0, 0);
        if (result > 0) {
            scsi(sense, 6, 18, 1);                  /* which also takes back "I have just been switched on" */
            delay_ms(100);
        }
    }
    if (result || scsi(capacity, 10, 8, 1)) {
        kprintf("[USB] the stick is not ready\n");
        stick.slot = 0;
        return;
    }
    const volatile uint8_t *b = (const volatile uint8_t *)stick.buffer;
    uint32_t last = big32(b), size = big32(b + 4);
    if (size != 512) {
        kprintf("[USB] the stick has sectors of %d bytes\n", (int)size);
        stick.slot = 0;
        return;
    }
    stick.sectors = last + 1;
    kprintf("[USB] stick ready, %d MB\n", (int)(stick.sectors / 2048));
}

static int write_now(uint32_t lba, uint32_t count, void *data);
static int flush_now(void);

static void stick_start(struct device *d, int in_address, int in_packet, int out_address, int out_packet, int interface,
                        int config)
{
    int in = 2 * (in_address & 15) + 1, out = 2 * (out_address & 15);

    h6_queue_discard();                         /* what waited was for the stick before */
    h6_queue_init(write_now, flush_now);
    stick.wrapper = alloc(128, 128);
    stick.buffer = alloc(BULK_MOST, BULK_MOST);
    if (!stick.wrapper || !stick.buffer || !ring_new(&stick.in_ring) || !ring_new(&stick.out_ring))
        return;

    if (in > d->entries)
        d->entries = in;
    if (out > d->entries)
        d->entries = out;
    input_clear(1 | (1u << in) | (1u << out));
    slot_context(d, 0, 0);
    endpoint_context(in, 6, in_packet, 0, &stick.in_ring, 3072);
    endpoint_context(out, 2, out_packet, 0, &stick.out_ring, 3072);
    if (command(input, (TRB_CONFIGURE << 10) | ((uint32_t)d->slot << 24), NULL) != CC_SUCCESS) {
        kprintf("[USB] the controller did not accept the stick\n");
        return;
    }
    h6_kept_forget();                           /* it may be another stick */
    stick.slot = d->slot;
    stick.in = in;
    stick.out = out;
    stick.in_packet = in_packet;
    stick.out_packet = out_packet;
    stick.interface = interface;
    stick.config = config;
    stick_ready();
}

static uint64_t ticks(void)
{
    uint64_t v;
    __asm__ volatile("isb; mrs %0, CNTVCT_EL0" : "=r"(v));
    return v;
}

uint32_t usb_h6_disk_sectors(void)
{
    return stick.slot ? stick.sectors : 0;
}

static int transfer(uint32_t lba, uint32_t count, void *data, int write)
{
    uint8_t *p = data;
    int short_read = !write && count <= H6_KEPT_MOST;

    if (!write && stick.slot && h6_kept_read(lba, count, p))
        return 0;
    while (count) {
        uint32_t n = count < BULK_MOST / 512 ? count : BULK_MOST / 512;
        volatile uint8_t *b = (volatile uint8_t *)stick.buffer;
        const uint8_t cdb[10] = { write ? 0x2a : 0x28, 0, lba >> 24, lba >> 16, lba >> 8, lba, 0, n >> 8, n, 0 };

        if (write)
            for (uint32_t i = 0; i < n * 512; i++)
                b[i] = p[i];
        uint64_t at = ticks();
        int failed = scsi(cdb, 10, n * 512, !write);
        h6_perf_add(write ? H6_PERF_STICK_WRITE : H6_PERF_STICK_READ, ticks() - at);
        if (failed || stick.missing) {
            if (write)
                h6_kept_drop(lba, count);       /* what the stick has now is not known */
            return -1;
        }
        if (!write)
            for (uint32_t i = 0; i < n * 512; i++)
                p[i] = b[i];
        if (write)
            h6_kept_written(lba, n, p);
        else if (short_read)
            h6_kept_fill(lba, n, p);
        p += n * 512;
        lba += n;
        count -= n;
    }
    return 0;
}

static int flush_now(void)
{
    static const uint8_t cdb[10] = { 0x35 };        /* SYNCHRONIZE CACHE, all of it */

    if (!stick.slot)
        return 0;
    /* a stick that does not know the command says so in its status, and stays in use */
    uint64_t at = ticks();
    int failed = scsi(cdb, 10, 0, 0);
    h6_perf_add(H6_PERF_STICK_FLUSH, ticks() - at);
    if (failed > 0) {
        /* why it says no: "no such command" (5) is nothing lost, it has no cache to be told about */
        static const uint8_t sense[6] = { 0x03, 0, 0, 0, 18, 0 };
        int key = -1;
        if (!scsi(sense, 6, 18, 1))
            key = ((const volatile uint8_t *)stick.buffer)[2] & 15;
        static int told = -2;
        if (key != told) {
            told = key;
            kprintf("[USB] the stick refused a flush, sense key %d\n", key);
        }
        if (key == 5)
            return 0;
    }
    return failed ? -1 : 0;
}

static int write_now(uint32_t lba, uint32_t count, void *data)
{
    return transfer(lba, count, data, 1);
}

static uint32_t write_calls;

uint32_t usb_h6_writes(void)
{
    return write_calls;
}

int usb_h6_disk(uint32_t lba, uint32_t count, void *data, int write)
{
    if (!write) {
        int r = transfer(lba, count, data, 0);
        if (!r && h6_queue_pending())
            h6_queue_over(lba, count, data);
        return r;
    }
    write_calls++;
    if (h6_queue_held() && stick.slot && !stick.missing) {
        if (!h6_queue_add(lba, count, data))
            return 0;
        /* no room: all that waits goes now */
        if (h6_queue_drain())
            return -1;
        if (!h6_queue_add(lba, count, data))
            return 0;
    }
    if (h6_queue_drain())           /* what waits was made first, and goes first */
        return -1;
    return transfer(lba, count, data, 1);
}

int usb_h6_disk_flush(void)
{
    if (h6_queue_held() && !h6_queue_add_flush())
        return 0;
    if (h6_queue_drain())
        return -1;
    return flush_now();
}

/* nobody has come for the queued writes for a second (the Amiga has stopped): do them */
void usb_h6_queue_idle(void)
{
    static uint32_t moves;
    static uint64_t since;

    if (!h6_queue_pending() || moves != h6_queue_moves() || !since) {
        moves = h6_queue_moves();
        since = h6_queue_pending() ? ticks() : 0;
    } else {
        uint64_t hz;
        asm volatile("mrs %0, CNTFRQ_EL0" : "=r"(hz));
        if (ticks() - since <= hz)
            return;
        (void)h6_queue_drain();
        since = 0;
    }
}

/* ---- the Ethernet adapter: what ecm_h6.c needs of the controller --------------------------------------------------- */

static int net_control(void *device, int reqtype, int request, int value, int index, void *buffer, int length)
{
    uint8_t *b = buffer;

    if (length > 512)
        return -1;
    int got = control(device, reqtype, request, value, index, length);
    if (reqtype & 0x80)
        for (int i = 0; i < got; i++)
            b[i] = data8(i);
    return got;
}

static int net_open(void *device, const struct ecm_h6_config *c)
{
    struct device *d = device;
    const int address[ECM_PIPES] = { c->in_address, c->out_address, c->int_address };
    const int packet[ECM_PIPES] = { c->in_packet, c->out_packet, c->int_packet };
    const int burst[ECM_PIPES] = { c->in_burst, c->out_burst, 0 };
    uint32_t add = 1;

    net.halted = 0;
    net.step = 0;

    for (int p = 0; p < ECM_PIPES; p++) {
        net.address[p] = address[p];
        net.dci[p] = address[p] ? 2 * (address[p] & 15) + (address[p] >> 7) : 0;
        if (!net.dci[p])
            continue;
        if (!ring_new(&net.ring[p]))
            return -1;
        if (net.dci[p] > d->entries)
            d->entries = net.dci[p];
        add |= 1u << net.dci[p];
    }
    input_clear(add);
    slot_context(d, 0, 0);
    for (int p = 0; p < ECM_PIPES; p++) {
        if (!net.dci[p])
            continue;
        int interrupt = p == ECM_PIPE_INT;
        /* endpoint types: 2 bulk out, 6 bulk in, 7 interrupt in */
        endpoint_context(net.dci[p], interrupt ? 7 : p == ECM_PIPE_IN ? 6 : 2, packet[p],
                         interrupt ? interval_of(d->speed, c->int_interval) : 0, &net.ring[p],
                         interrupt ? packet[p] : 1514);
        uintptr_t e = input_context(1 + net.dci[p]);
        wr32le(e + 4, rd32le(e + 4) | ((uint32_t)burst[p] << 8));
    }
    if (command(input, (TRB_CONFIGURE << 10) | ((uint32_t)d->slot << 24), NULL) != CC_SUCCESS) {
        kprintf("[USB] the controller did not accept the network adapter\n");
        return -1;
    }
    net.slot = d->slot;
    return 0;
}

static void *net_alloc(void *device, uint32_t size, uint32_t align)
{
    (void)device;
    return (void *)alloc(size, align);
}

static void net_submit(void *device, int pipe, void *buffer, uint32_t length)
{
    (void)device;
    give(net.slot, net.dci[pipe], &net.ring[pipe], (uintptr_t)buffer, length, (TRB_NORMAL << 10) | (1 << 5) | (1 << 2));
    doorbell(net.slot, net.dci[pipe]);
}

static void net_recover(void *device, int pipe)
{
    (void)device;
    net.halted |= 1u << pipe;
    net_recover_start();
}

static void net_start(struct device *d, const struct ecm_h6_config *c)
{
    const struct ecm_h6_usb usb = { d, net_control, net_open, net_alloc, net_submit, net_recover };

    if (ecm_h6_attach(&usb, c)) {
        kprintf("[USB] the network adapter could not be set up\n");
        return;
    }
    uint8_t m[6];
    ecm_h6_mac(m);
    kprintf("[USB] network adapter ready, %02x:%02x:%02x:%02x:%02x:%02x\n", m[0], m[1], m[2], m[3], m[4], m[5]);
}

/*
 * An adapter may offer CDC-ECM as only one of its configurations (the RTL8153's first is its maker's own). Look through
 * them all; when one has it, select it and start the adapter. 1 when the device was taken.
 */
static int net_other_config(struct device *d, int configs)
{
    static uint8_t descriptor[512];
    struct ecm_h6_config c;

    for (int i = 0; i < configs && i < 8; i++) {
        if (control(d, 0x80, 6, 0x200 | i, 0, 9) != 9)
            continue;
        int total = data8(2) | (data8(3) << 8);
        if (total > 512)
            total = 512;
        total = control(d, 0x80, 6, 0x200 | i, 0, total);
        for (int j = 0; j < total; j++)
            descriptor[j] = data8(j);
        if (total < 9 || !ecm_h6_parse(descriptor, total, &c))
            continue;
        if (control(d, 0x00, 9, c.config_value, 0, 0) < 0)
            return 0;
        net_start(d, &c);
        return 1;
    }
    return 0;
}

/* the receive pipe and the number of send pipes, from the configuration descriptor just read into data */
static void wifi_start(struct device *d, int total)
{
    int in_address = 0, in_packet = 0;

    air.out_pipes = 0;
    for (int at = 0; at + 7 <= total && data8(at) >= 2; at += data8(at)) {
        if (data8(at + 1) != 5 || (data8(at + 3) & 3) != 2)
            continue;
        if (data8(at + 2) & 0x80) {
            in_address = data8(at + 2);
            in_packet = data8(at + 4) | (data8(at + 5) << 8);
        } else {
            if (air.out_pipes < 2) {
                air_out[air.out_pipes].address = data8(at + 2);
                air_out[air.out_pipes].packet = data8(at + 4) | (data8(at + 5) << 8);
            }
            air.out_pipes++;
        }
    }
    air.done = air.taken = air.asked = 0;
    int short_of = 0;
    for (uint32_t k = 0; k < WIFI_RECEIVES; k++)        /* kept for the next time the adapter is plugged in */
        if (!air.buffer[k] && !(air.buffer[k] = alloc(WIFI_RECEIVE, WIFI_RECEIVE)))
            short_of = 1;
    if (!in_address || !air.out_pipes || short_of || !ring_again(&air.ring)) {
        kprintf("[USB] the Wi-Fi adapter could not be set up\n");
        return;
    }
    air.dci = 2 * (in_address & 15) + 1;
    if (air.dci > d->entries)
        d->entries = air.dci;
    uint32_t pipes = 1u << air.dci;
    air_out[0].dci = air_out[1].dci = 0;
    for (int i = 0; i < 2 && i < air.out_pipes; i++) {
        struct wifi_out *o = &air_out[i];

        o->dci = 2 * (o->address & 15);
        o->put = o->done = o->failed = 0;
        o->code = 0;
        if (!ring_again(&o->ring)) {
            kprintf("[USB] the Wi-Fi adapter could not be set up\n");
            return;
        }
        for (int k = 0; k < WIFI_SENDS; k++)
            if (!o->buffer[k] && !(o->buffer[k] = alloc(WIFI_SEND_MOST, WIFI_SEND_MOST))) {
                kprintf("[USB] the Wi-Fi adapter could not be set up\n");
                return;
            }
        pipes |= 1u << o->dci;
        if (o->dci > d->entries)
            d->entries = o->dci;
    }
    input_clear(1 | pipes);
    slot_context(d, 0, 0);
    endpoint_context(air.dci, 6, in_packet, 0, &air.ring, 3072);
    for (int i = 0; i < 2 && i < air.out_pipes; i++)
        endpoint_context(air_out[i].dci, 2, air_out[i].packet, 0, &air_out[i].ring, 3072);
    if (command(input, (TRB_CONFIGURE << 10) | ((uint32_t)d->slot << 24), NULL) != CC_SUCCESS) {
        kprintf("[USB] the controller did not accept the Wi-Fi adapter\n");
        return;
    }
    wifi = d;
    wifi_setups++;
    kprintf("[USB] Wi-Fi adapter, %d send pipes\n", air.out_pipes);
}

/* what the adapters call themselves, for the settings screen */
static struct named {
    int slot;                                   /* 0: none */
    char text[72];                              /* the maker, then the product */
    int product_at;
} adapters[2][2];                               /* [Ethernet, Wi-Fi][not supported, supported] */

/* one of a device's strings, added at out: how many characters. Writes over data */
static int string_read(struct device *d, int string, char *out, int most)
{
    int n = 0;

    if (string && control(d, 0x80, 6, 0x300 | string, 0x409, 255) >= 4)
        for (int i = 2; i + 1 < data8(0) && n < most; i += 2)
            out[n++] = data8(i) >= 32 && data8(i) < 127 && !data8(i + 1) ? (char)data8(i) : '?';
    while (n && out[n - 1] == ' ')
        n--;
    return n;
}

/* the maker and product of a device (strings: their indexes, maker high), or with no product its numbers; a driverless one has both. Writes over data */
static void adapter_note(struct device *d, int which, int supported, int string, uint16_t vendor, uint16_t product,
                         const char *name)
{
    struct named *a = &adapters[which][supported];
    char maker[24];
    int m = name ? 0 : string_read(d, string >> 8, maker, sizeof maker - 1), n = 0, p;

    maker[m] = 0;
    if (name) {
        while (name[n] && n < 32)
            a->text[n] = name[n], n++;
        p = 0;
    } else {
        p = m ? m + 1 : 0;                  /* room for "maker " before it */
        n = string_read(d, string & 255, a->text + p, 32);
        a->text[p + n] = 0;
        int i = 0;
        while (i < m && n >= m && (a->text[p + i] | 32) == (maker[i] | 32))
            i++;
        if (m && i == m) {                  /* the product says the maker itself */
            for (i = 0; i < n; i++)
                a->text[i] = a->text[p + i];
            p = 0;
        } else if (m) {
            for (i = 0; i < m; i++)
                a->text[i] = maker[i];
            a->text[m] = ' ';
        }
        n += p;
    }
    while (n && a->text[n - 1] == ' ')
        n--;
    a->product_at = p < n ? p : n;
    if (!supported || !n) {
        if (n)
            a->text[n++] = ' ';
        for (int shift = 28; shift >= 0; shift -= 4) {
            a->text[n++] = "0123456789abcdef"[(((uint32_t)vendor << 16 | product) >> shift) & 15];
            if (shift == 16)
                a->text[n++] = ':';
        }
    }
    a->text[n] = 0;
    a->slot = d->slot;
}

static int has(const char *text, const char *word)
{
    for (; *text; text++) {
        int i = 0;
        while (word[i] && (text[i] | 32) == (word[i] | 32))
            i++;
        if (!word[i])
            return 1;
    }
    return 0;
}

/* a device nothing has taken: is it a network adapter? Known numbers first, then what it calls itself */
static void adapter_unknown(struct device *d, int string, uint16_t vendor, uint16_t product)
{
    static const struct { uint16_t vendor, product; uint8_t wifi; } known[] = {
        { 0x0bda, 0x8176, 1 }, { 0x0bda, 0x8178, 1 }, { 0x0bda, 0x8812, 1 }, { 0x148f, 0x5370, 1 },
        { 0x148f, 0x7601, 1 }, { 0x0cf3, 0x9271, 1 }, { 0x0b95, 0x772b, 0 }, { 0x0b95, 0x1790, 0 },
        { 0x0424, 0xec00, 0 }, { 0x0a46, 0x9601, 0 }, { 0x0fe6, 0x9700, 0 },
    };
    int which = -1;

    for (int i = 0; i < (int)(sizeof known / sizeof known[0]); i++)
        if (known[i].vendor == vendor && known[i].product == product)
            which = known[i].wifi;
    adapter_note(d, 0, 0, string, vendor, product, 0);      /* read once, then put where it belongs */
    const char *text = adapters[0][0].text + adapters[0][0].product_at;     /* not the maker's name */
    if (which < 0)
        which = has(text, "802.11") || has(text, "wlan") || has(text, "wi-fi") || has(text, "wifi") ? 1 :
                has(text, "ethernet") || has(text, "lan") ? 0 : -1;
    if (which == 1)
        adapters[1][0] = adapters[0][0];
    if (which != 0)
        adapters[0][0].slot = 0;
    if (which >= 0)
        kprintf("[USB] %s adapter with no driver here: %s\n", which ? "Wi-Fi" : "network", adapters[which][0].text);
}

const char *usb_h6_adapter(int which, int *supported)
{
    for (int i = 1; i >= 0; i--) {
        struct named *a = &adapters[which][i];
        if (a->slot && devices[a->slot].slot) {
            *supported = i;
            return a->text;
        }
    }
    return 0;
}

void usb_h6_adapter_where(int which, char out[24])
{
    const char *say = "";
    int port = 0, n = 0;

    for (int i = 1; i >= 0; i--) {
        struct named *a = &adapters[which][i];
        if (!a->slot || !devices[a->slot].slot)
            continue;
        struct device *d = &devices[a->slot];
        if (d->root_port >= EHCI_ROOT) {
            say = (d->root_port - EHCI_ROOT) / 16 % 2 ? "internal socket" : "socket 1";
        } else {
            say = "hub, port ";
            port = d->depth ? (d->route >> (4 * (d->depth - 1))) & 15 : d->root_port;
        }
        break;
    }
    while (say[n]) {
        out[n] = say[n];
        n++;
    }
    if (port >= 10)
        out[n++] = (char)('0' + port / 10);
    if (port)
        out[n++] = (char)('0' + port % 10);
    out[n] = 0;
}

static void enumerate(int root_port, int speed, uint32_t route, int depth, int tt_slot, int tt_port)
{
    int max0 = speed == SPEED_SUPER ? 512 : speed == SPEED_HIGH ? 64 : 8;
    int slot = 0;
    struct device *d;

    if (root_port >= EHCI_ROOT) {
        for (slot = MAX_SLOTS + 1; slot <= SLOTS && devices[slot].slot; slot++)
            ;
        if (slot > SLOTS) {
            kprintf("[USB] no slot for a new device\n");
            return;
        }
        d = &devices[slot];
        d->slot = slot;
        d->speed = speed;
        d->root_port = root_port;
        d->route = route;
        d->depth = depth;
        d->tt_slot = tt_slot;
        d->tt_port = tt_port;
        d->entries = 1;
        d->is_hub = 0;

        int bus = (root_port - EHCI_ROOT) / 16;
        int tt = ON_EHCI(tt_slot) ? EHCI_DEV(tt_slot) + 1 : 0;

        if (!ehci_h6_device(EHCI_DEV(slot), bus, 0, speed, max0, tt, tt_port) ||
            control(d, 0x00, 5, EHCI_DEV(slot) + 1, 0, 0) < 0) {
            kprintf("[USB] a device did not take an address\n");
            ehci_h6_close(EHCI_DEV(slot));
            d->slot = 0;
            return;
        }
        delay_ms(10);
        ehci_h6_device(EHCI_DEV(slot), bus, EHCI_DEV(slot) + 1, speed, max0, tt, tt_port);
    } else {
        if (command(0, TRB_ENABLE_SLOT << 10, &slot) != CC_SUCCESS || slot < 1 || slot > MAX_SLOTS) {
            kprintf("[USB] no slot for a new device\n");
            return;
        }

        d = &devices[slot];
        d->slot = slot;
        d->speed = speed;
        d->root_port = root_port;
        d->route = route;
        d->depth = depth;
        d->tt_slot = tt_slot;
        d->tt_port = tt_port;
        d->entries = 1;
        d->is_hub = 0;
        d->context = alloc(32 * context_size, 4096);
        if (!d->context || !ring_new(&d->ep0))
            return;
        wr64(dcbaa + 8 * slot, d->context);

        input_clear(3);
        slot_context(d, 0, 0);
        endpoint_context(1, 4, max0, 0, &d->ep0, 8);
        if (command(input, (TRB_ADDRESS << 10) | ((uint32_t)slot << 24), NULL) != CC_SUCCESS) {
            kprintf("[USB] a device did not take an address\n");
            return;
        }
        delay_ms(10);
    }

    if (control(d, 0x80, 6, 0x100, 0, 8) != 8)
        return;
    if (speed == SPEED_FULL && data8(7) != max0 && ON_EHCI(slot)) {
        int tt = ON_EHCI(tt_slot) ? EHCI_DEV(tt_slot) + 1 : 0;
        ehci_h6_device(EHCI_DEV(slot), (root_port - EHCI_ROOT) / 16, EHCI_DEV(slot) + 1, speed, data8(7), tt, tt_port);
    } else if (speed == SPEED_FULL && data8(7) != max0) {
        input_clear(2);
        endpoint_context(1, 4, data8(7), 0, &d->ep0, 8);
        command(input, (TRB_EVALUATE << 10) | ((uint32_t)slot << 24), NULL);
    }
    if (control(d, 0x80, 6, 0x100, 0, 18) != 18)
        return;

    for (int i = 0; i < 4; i++)                 /* this number is another device's now */
        if ((&adapters[0][0])[i].slot == d->slot)
            (&adapters[0][0])[i].slot = 0;

    int device_class = data8(4);
    int configs = data8(17);
    int string = data8(14) << 8 | data8(15);    /* its maker and what it calls itself */
    uint16_t vendor = data8(8) | (data8(9) << 8), product = data8(10) | (data8(11) << 8);
    kprintf("[USB] device %04x:%04x\n", vendor, product);

    if (device_class != 9 && configs > 1 && !ecm_h6_present() && net_other_config(d, configs)) {
        if (ecm_h6_present())
            adapter_note(d, 0, 1, string, vendor, product, 0);
        return;
    }

    if (control(d, 0x80, 6, 0x200, 0, 9) != 9)
        return;
    int total = data8(2) | (data8(3) << 8);
    int config = data8(5);
    if (total > 512)
        total = 512;
    total = control(d, 0x80, 6, 0x200, 0, total);
    if (total < 9 || control(d, 0x00, 9, config, 0, 0) < 0)
        return;

    if (device_class == 9) {
        hub(d);
        return;
    }

    /* Realtek's 8188EUS, under its own numbers or Edimax's, and the older 8188CUS */
    int eus = (vendor == 0x7392 && product == 0xb811) || (vendor == 0x0bda && product == 0x8179);
    if (eus || (vendor == 0x0bda && product == 0x8176)) {
        wifi_chip = eus ? H6_WIFI_8188EU : H6_WIFI_8188CUS;
        wifi_start(d, total);
        adapter_note(d, 1, 1, string, vendor, product, 0);
        return;
    }

    /* keyboard, mouse and gamepad interfaces, each with its interrupt endpoint */
    struct interface found[MAX_HID];
    int n = 0, last = -1;
    struct interface f = { 0 };

    for (int i = 0; i + 2 <= total && data8(i) >= 2; i += data8(i)) {
        if (data8(i + 1) == 4) {
            f.kind = 0;
            last = -1;
            f.report = 0;
            f.number = data8(i + 2);
            if (data8(i + 3) != 0)
                continue;
            if (data8(i + 5) == 3)
                f.kind = data8(i + 6) == 1 && data8(i + 7) == 1 ? HID_KEYBOARD :
                         data8(i + 6) == 1 && data8(i + 7) == 2 ? HID_MOUSE : HID_PAD;
            else if (data8(i + 5) == 0xff && data8(i + 6) == 0x5d && data8(i + 7) == 0x01)
                f.kind = HID_XINPUT;
        } else if (data8(i + 1) == 0x21 && data8(i) >= 9) {
            /* the HID descriptor, before the endpoint or after it */
            f.report = data8(i + 7) | (data8(i + 8) << 8);
            if (last >= 0)
                found[last].report = f.report;
        } else if (data8(i + 1) == 5 && f.kind && (data8(i + 2) & 0x80) && (data8(i + 3) & 3) == 3 && n < MAX_HID) {
            f.address = data8(i + 2);
            f.max_packet = data8(i + 4) | ((data8(i + 5) & 7) << 8);
            f.interval = data8(i + 6);
            last = n;
            found[n++] = f;
            f.kind = 0;
        }
    }

    /* a stick: mass storage, SCSI commands, bulk-only transport, with one bulk endpoint each way */
    int storage = 0, in = 0, out = 0, in_packet = 0, out_packet = 0, number = 0;

    for (int i = 0; i + 2 <= total && data8(i) >= 2; i += data8(i)) {
        if (data8(i + 1) == 4) {
            if (storage && in && out)
                break;
            storage = data8(i + 5) == 8 && data8(i + 6) == 6 && data8(i + 7) == 0x50 && data8(i + 3) == 0;
            in = out = 0;
            number = data8(i + 2);
        } else if (data8(i + 1) == 5 && storage && (data8(i + 3) & 3) == 2) {
            int packet = data8(i + 4) | ((data8(i + 5) & 7) << 8);
            if (data8(i + 2) & 0x80) {
                in = data8(i + 2);
                in_packet = packet;
            } else {
                out = data8(i + 2);
                out_packet = packet;
            }
        }
    }
    /* only now: their requests write over the descriptors above */
    for (int i = 0; i < n; i++)
        interface_start(d, &found[i], vendor, product);

    if (storage && in && out && !stick.slot)
        stick_start(d, in, in_packet, out, out_packet, number, config);

    /* an adapter with CDC-ECM as its only configuration; last, as starting it reuses the buffer just read */
    if (!storage && !n) {
        static uint8_t descriptor[512];
        struct ecm_h6_config c;

        for (int i = 0; i < total; i++)
            descriptor[i] = data8(i);
        if (ecm_h6_parse(descriptor, total, &c)) {
            if (ecm_h6_present())
                return;                         /* a second one: left alone */
            net_start(d, &c);
            if (ecm_h6_present()) {
                adapter_note(d, 0, 1, string, vendor, product, 0);
                return;
            }
        }
        adapter_unknown(d, string, vendor, product);
    }
}

static int wait_bit(uintptr_t reg, uint32_t mask, uint32_t value, uint32_t ms)
{
    uint64_t end = now_us() + ms * 1000ULL;

    while ((rd32le(reg) & mask) != value)
        if (now_us() > end)
            return 0;
    return 1;
}

/* a root port that just came up with something on it, at boot or afterwards: bring it up and enumerate it */
static void port_connected(int p)
{
    uint32_t sc = rd32le(op + PORTSC(p));

    if (!(sc & PORT_PED)) {
        /* a USB 2 port is enabled by resetting it; a USB 3 port enables itself */
        wr32le(op + PORTSC(p), PORT_PP | PORT_PR);
        wait_bit(op + PORTSC(p), PORT_PRC, PORT_PRC, 500);
        delay_ms(50);
        sc = rd32le(op + PORTSC(p));
    }
    wr32le(op + PORTSC(p), PORT_PP | (sc & PORT_CHANGES));
    if (!(sc & PORT_PED)) {
        kprintf("[USB] root port %d did not come up\n", p);
        return;
    }
    kprintf("[USB] root port %d, speed %d\n", p, (sc >> 10) & 15);
    enumerate(p, (sc >> 10) & 15, 0, 0, 0, 0);
}

/* a root port's connect status changed, while running: bring a new device up, or notice one that left */
/* whatever was on this root port, however deep its own hub tree went, is gone */
static void root_gone(int p)
{
    for (int slot = 1; slot <= SLOTS; slot++)
        if (devices[slot].slot && devices[slot].root_port == p) {
            if (ON_EHCI(slot))
                ehci_h6_close(EHCI_DEV(slot));
            if (wifi && wifi->slot == slot)
                wifi = 0;
            if (stick.slot == slot)
                stick.slot = 0;
            if (net.slot == slot) {
                net.slot = 0;
                ecm_h6_reset();          /* its own "present" flag must clear too, or a new one is refused */
            }
            for (int i = 0; i < hid_count; i++)
                if (hids[i].slot == slot) {
                    for (int k = hids[i].first_pad; k < hids[i].first_pad + hids[i].pads; k++)
                        usb_h6_pad(k, 0);
                    hids[i].slot = 0;          /* or the next device given this number is taken for it */
                }
            devices[slot].slot = 0;
        }
}

static void port_changed(int p)
{
    uint32_t sc = rd32le(op + PORTSC(p));

    wr32le(op + PORTSC(p), PORT_PP | (sc & PORT_CHANGES));
    if (sc & PORT_CCS) {
        /* a change notice for a port the static boot scan (or an earlier notice) already brought up: nothing new */
        for (int slot = 1; slot <= SLOTS; slot++)
            if (devices[slot].slot && devices[slot].root_port == p && devices[slot].depth == 0)
                return;
        kprintf("[USB] root port %d, something plugged in\n", p);
        port_connected(p);
        return;
    }
    root_gone(p);
}

static void ehci_changed(int bus, int p)
{
    int root = EHCI_ROOT + 16 * bus + p;

    if (!ehci_h6_port_connected(bus, p)) {
        root_gone(root);
        return;
    }
    for (int slot = 1; slot <= SLOTS; slot++)
        if (devices[slot].slot && devices[slot].root_port == root && devices[slot].depth == 0) {
            /* a late notice for what is set up already (seen on the A1200): the port would be off had it left */
            if (ehci_h6_port_enabled(bus, p))
                return;
            root_gone(root);                /* it came out and went back in */
        }
    delay_ms(100);
    int speed = ehci_h6_port_reset(bus, p);
    if (speed)
        enumerate(root, speed, 0, 0, 0, 0);
}

static void scan(int bus);

/* start an EHCI controller and what is plugged into it; after usb_h6_init() */
void usb_h6_ehci(uintptr_t regs)
{
    int bus = ehci_h6_add(regs);

    if (bus >= 0)
        scan(bus);
}

/* after usb_h6_ehci() of the same socket: the controller for slower devices straight in it */
void usb_h6_ohci(uintptr_t regs)
{
    int bus = ehci_h6_add_companion(regs);

    if (bus >= 0)
        scan(bus);
}

static void scan_now(int bus)
{
    for (int p = 1; p <= ehci_h6_ports(bus); p++) {
        ehci_h6_port_changed(bus, p);       /* what is there now is not news */
        ehci_pending[bus] &= ~(1 << (p - 1));
        if (ehci_h6_port_connected(bus, p)) {
            kprintf("[USB] %s socket %d, something in it\n", bus < OHCI_BUS ? "EHCI" : "OHCI", bus % 2 + 1);
            ehci_changed(bus, p);
            usb_h6_found();
        }
    }
}

static void scan(int bus)
{
    delay_ms(500);
    scan_now(bus);
}

__attribute__((weak)) void usb_h6_found(void)
{
}

int usb_h6_begin(uintptr_t xhci, uintptr_t dma, uint32_t dma_size)
{
    uint32_t caplength = rd32le(xhci) & 0xff;
    uint32_t params1 = rd32le(xhci + 0x04);
    uint32_t params2 = rd32le(xhci + 0x08);

    op = xhci + caplength;
    db = xhci + (rd32le(xhci + 0x14) & ~3u);
    rt = xhci + (rd32le(xhci + 0x18) & ~0x1fu);
    context_size = (rd32le(xhci + 0x10) & 4) ? 64 : 32;
    max_ports = params1 >> 24;
    dma_next = dma;
    dma_end = dma + dma_size;
    begun = 0;
    events.base = 0;
    hid_count = 0;
    pad_count = 0;
    stick.slot = 0;
    net.slot = 0;
    wifi = 0;
    for (int i = 0; i < 4; i++)
        (&adapters[0][0])[i].slot = 0;
    ecm_h6_reset();
    ehci_h6_forget_all();
    for (int i = 0; i < EHCI_BUSES; i++)
        ehci_pending[i] = 0;
    for (int i = 0; i <= SLOTS; i++)
        devices[i].slot = 0;

    wr32le(op + USBCMD, rd32le(op + USBCMD) & ~1u);
    wait_bit(op + USBSTS, 1, 1, 100);
    wr32le(op + USBCMD, 2);                         /* reset */
    if (!wait_bit(op + USBCMD, 2, 0, 1000) || !wait_bit(op + USBSTS, 1 << 11, 0, 1000)) {
        kprintf("[USB] the controller did not reset\n");
        return 0;
    }

    int slots = params1 & 0xff;
    if (slots > MAX_SLOTS)
        slots = MAX_SLOTS;
    wr32le(op + CONFIG, slots);

    dcbaa = alloc(8 * (MAX_SLOTS + 1), 4096);
    input = alloc(33 * 64, 4096);
    data = alloc(DESCRIPTOR_MOST, DESCRIPTOR_MOST);

    int scratch = ((params2 >> 21) & 0x1f) << 5 | (params2 >> 27);
    if (scratch) {
        uintptr_t array = alloc(8 * scratch, 4096);
        if (!array)
            return 0;
        for (int i = 0; i < scratch; i++) {
            uintptr_t page = alloc(4096, 4096);
            if (!page)
                return 0;
            wr64(array + 8 * i, page);
        }
        wr64(dcbaa, array);
    }
    wr64(op + DCBAAP, dcbaa);

    uintptr_t table = alloc(16, 64);
    if (!ring_new(&cmd) || !ring_new(&events) || !table || !data)
        return 0;
    wr64(op + CRCR, cmd.base | cmd.cycle);
    wr64(table, events.base);
    wr32le(table + 8, RING_TRBS);
    wr32le(rt + 0x28, 1);                           /* one event ring segment */
    wr64(rt + 0x38, events.base);
    wr64(rt + 0x30, table);
    wr32le(rt + 0x20, 2);                           /* interrupter 0: IE, so a real controller keeps putting events
                                                        on the ring after the one it raises for the boot-time scan,
                                                        even though nothing here answers the interrupt itself */
    barrier();
    wr32le(op + USBCMD, 1 | 4);                     /* run, and INTE to match */

    for (int p = 1; p <= max_ports; p++)
        wr32le(op + PORTSC(p), PORT_PP);
    begun = 1;
    return 1;
}

void usb_h6_add(uintptr_t ehci, uintptr_t ohci)
{
    if (ehci)
        ehci_h6_add(ehci);
    if (ohci)
        ehci_h6_add_companion(ohci);
}

int usb_h6_scan(void)
{
    int handed = 0;

    delay_ms(500);
    usb_h6_found();
    for (int p = 1; begun && p <= max_ports; p++)
        if (rd32le(op + PORTSC(p)) & PORT_CCS) {
            port_connected(p);
            usb_h6_found();
        }
    for (int bus = 0; bus < EHCI_BUSES; bus++) {
        if (bus == OHCI_BUS && handed)
            delay_ms(200);                  /* a slower device shows itself to the other controller first */
        for (int p = 1; bus < OHCI_BUS && p <= ehci_h6_ports(bus); p++)
            handed |= ehci_h6_port_connected(bus, p) != 0;
        scan_now(bus);
    }
    return hid_count;
}

int usb_h6_init(uintptr_t xhci, uintptr_t dma, uint32_t dma_size)
{
    return usb_h6_begin(xhci, dma, dma_size) ? usb_h6_scan() : 0;
}

/* ---- the H6 ---------------------------------------------------------------------------------------------------- */

#define H6_CCU          0x03001000UL
#define H6_R_PIO        0x07022000UL
#define H6_DWC3         0x05200000UL
#define H6_USB3_PHY     0x05210000UL
#define H6_PHY0         0x05100400UL    /* the leftmost socket's PHY: ISCR, +0x10 PHYCTL, +0x20 OTGCTL */
#define H6_PMU0         0x05101800UL
#define H6_PMU3         0x05311800UL

static void set_bits(uintptr_t reg, uint32_t clear, uint32_t set)
{
    wr32le(reg, (rd32le(reg) & ~clear) | set);
}

void usb_h6_power_on(void)
{
    /* the sockets' 5 V: PM0 out, high */
    set_bits(H6_R_PIO + 0x24, 7, 1);
    set_bits(H6_R_PIO + 0x34, 0, 1);

    set_bits(H6_CCU + 0xa74, 0, (1u << 29) | (1u << 30));       /* the PHY's clock and reset */
    set_bits(H6_CCU + 0xa8c, 0, (1u << 5) | (1u << 21));        /* the controller's */
    delay_ms(20);

    set_bits(H6_USB3_PHY + 0x20, 0, (3u << 1) | (1u << 24) | (1u << 26));
    set_bits(H6_USB3_PHY + 0x14, 0, 1u << 6);
    set_bits(H6_USB3_PHY + 0x00, 0, 3u << 12);
    wr32le(H6_USB3_PHY + 0x18, 0x0047fc87);
    set_bits(H6_USB3_PHY + 0x1c, 0x01ffffff,
             7u | (7u << 3) | (0x55u << 6) | (0x20u << 13) | (0x15u << 19));

    /* the DesignWare block: reset the core and its PHY side, then host mode */
    set_bits(H6_DWC3 + 0xc110, 0, 1u << 11);
    set_bits(H6_DWC3 + 0xc2c0, 0, 1u << 31);
    set_bits(H6_DWC3 + 0xc200, 0, 1u << 31);
    delay_ms(100);
    set_bits(H6_DWC3 + 0xc2c0, 1u << 31, 0);
    set_bits(H6_DWC3 + 0xc200, 1u << 31, 0);
    delay_ms(100);
    set_bits(H6_DWC3 + 0xc110, 1u << 11, 0);
    set_bits(H6_DWC3 + 0xc110, 3u << 12, 1u << 12);
    delay_ms(100);
}

/*
 * The other two sockets: the leftmost (PHY 0, shared with the OTG controller that FEL uses) and the one inside by the
 * floppy drive (PHY 3). As Linux's phy-sun4i-usb.c and ccu-sun50i-h6.c have them.
 */
void usb_h6_power_on_ehci(void)
{
    set_bits(H6_CCU + 0xa70, 3u << 24, (1u << 29) | (1u << 31));   /* PHY clock, OHCI clock */
    set_bits(H6_CCU + 0xa7c, 3u << 24, (1u << 29) | (1u << 31));
    set_bits(H6_CCU + 0xa8c, 0, (1u << 0) | (1u << 4) | (1u << 3) | (1u << 7));
    set_bits(H6_CCU + 0xa70, 0, 1u << 30);                          /* the PHYs out of reset */
    set_bits(H6_CCU + 0xa7c, 0, 1u << 30);
    set_bits(H6_CCU + 0xa8c, 0, (1u << 16) | (1u << 20) | (1u << 19) | (1u << 23));
    delay_ms(10);

    set_bits(H6_PHY0 + 0x10, 1u << 3, 1u << 5);                     /* not powered down; VBUS taken as good */
    set_bits(H6_PMU0, 0, 0x701);
    /* a socket, not a device: pull-ups on, ID low, VBUS high, and PHY 0 to the EHCI rather than the OTG controller */
    set_bits(H6_PHY0, 0xf000, (1u << 16) | (1u << 17) | (2u << 14) | (3u << 12));
    set_bits(H6_PHY0 + 0x20, 1, 0);
    set_bits(H6_PMU3, 0, 0x701);
}

/* ---- the Wi-Fi adapter: what wifi_h6.c needs of the controller -------------------------------------------------------- */

int usb_h6_wifi_present(void)
{
    return wifi != 0;
}

uint32_t usb_h6_wifi_generation(void)
{
    return wifi ? wifi_setups : 0;
}

int usb_h6_wifi_chip(void)
{
    return wifi_chip;
}

int usb_h6_wifi_out_pipes(void)
{
    return air.out_pipes;
}

uint64_t usb_h6_wifi_now(void *ctx)
{
    (void)ctx;
    return now_us();
}

void usb_h6_wifi_sent(uint32_t *done, uint32_t *failed, int *code)
{
    *done = air_out[0].done + air_out[1].done;
    *failed = air_out[0].failed + air_out[1].failed;
    *code = air_out[0].failed ? air_out[0].code : air_out[1].code;
}

int usb_h6_wifi_send(void *ctx, int pipe, const uint8_t *bytes, int length)
{
    (void)ctx;
    struct wifi_out *o = &air_out[pipe & 1];

    if (!wifi || !o->dci || length <= 0 || length > (int)WIFI_SEND_MOST || o->put - o->done >= WIFI_SENDS)
        return -1;
    uint8_t *to = (uint8_t *)o->buffer[o->put % WIFI_SENDS];
    for (int i = 0; i < length; i++)
        to[i] = bytes[i];
    barrier();
    give(wifi->slot, o->dci, &o->ring, (uintptr_t)to, (uint32_t)length, (TRB_NORMAL << 10) | (1 << 5));
    o->put++;
    doorbell(wifi->slot, o->dci);
    return 0;
}

int usb_h6_wifi_receive(void *ctx, const uint8_t **data_out, uint32_t timeout_us)
{
    (void)ctx;
    if (!wifi)
        return 0;
    /* ask again for what was handed out before this call: the driver is through with it */
    if (air.asked - air.taken < WIFI_RECEIVES) {
        while (air.asked - air.taken < WIFI_RECEIVES) {
            give(wifi->slot, air.dci, &air.ring, air.buffer[air.asked % WIFI_RECEIVES], WIFI_RECEIVE,
                 (TRB_NORMAL << 10) | (1 << 5) | (1 << 2));
            air.asked++;
        }
        doorbell(wifi->slot, air.dci);
    }
    uint64_t end = now_us() + timeout_us;
    while (air.done == air.taken && now_us() < end)
        usb_h6_poll();
    if (!wifi || air.done == air.taken)
        return 0;
    uint32_t i = air.taken % WIFI_RECEIVES;
    if (air.code[i] != CC_SUCCESS && air.code[i] != CC_SHORT)
        return 0;                       /* a halted pipe stays so: nothing more is heard */
    air.taken++;
    barrier();
    *data_out = (const uint8_t *)air.buffer[i];
    return (int)(WIFI_RECEIVE - air.left[i]);
}

/* Realtek's registers: request 5, the address as the value */
int usb_h6_wifi_reg(void *ctx, int write, uint16_t addr, void *buf, int len)
{
    uint8_t *b = buf;

    (void)ctx;
    if (!wifi || len < 0 || len > 256)
        return -1;
    if (write)
        for (int i = 0; i < len; i++)
            ((volatile uint8_t *)data)[i] = b[i];
    int got = control(wifi, write ? 0x40 : 0xc0, 5, addr, 0, len);
    static uint32_t told;                       /* the first that fails, once for each time it is set up */
    if (got != len && told != wifi_setups) {
        told = wifi_setups;
        kprintf("[USB] Wi-Fi %s of register %04x, %d bytes, failed: got %d, code %d\n", write ? "write" : "read", addr,
                len, got, wait_code);
    }
    if (!write)
        for (int i = 0; i < got && i < len; i++)
            b[i] = data8(i);
    return got;
}

void usb_h6_wifi_wait(void *ctx, uint32_t us)
{
    uint64_t hz, from = ticks();

    (void)ctx;
    asm volatile("mrs %0, CNTFRQ_EL0" : "=r"(hz));
    while (ticks() - from < us * hz / 1000000u)
        ;
}
