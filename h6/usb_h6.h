/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * A small USB host driver: an xHCI controller, hubs, the boot protocol of keyboards and mice, gamepads and joysticks,
 * and a USB stick. See usb_h6.c.
 */

#ifndef USB_H6_H
#define USB_H6_H

#include <stdint.h>

/*
 * xhci: the controller's registers. dma: memory the controller and the CPU see the same way (uncached), 4 KB aligned,
 * with the same address for both. Returns the number of keyboard, mouse and gamepad interfaces found. Takes a few seconds.
 */
int usb_h6_init(uintptr_t xhci, uintptr_t dma, uint32_t dma_size);

/*
 * The same with the other sockets' controllers, and one wait for what is plugged into any of them: usb_h6_begin(), then
 * usb_h6_add() for each socket (0: it has none of that kind), then usb_h6_scan(). usb_h6_found() is called at each step
 */
int usb_h6_begin(uintptr_t xhci, uintptr_t dma, uint32_t dma_size);
void usb_h6_add(uintptr_t ehci, uintptr_t ohci);
int usb_h6_scan(void);
void usb_h6_found(void);

/* another pair of sockets, each with an EHCI controller of its own; after usb_h6_init(), registers mapped */
void usb_h6_ehci(uintptr_t regs);
/* then the same socket's OHCI controller, for a slower device straight in it */
void usb_h6_ohci(uintptr_t regs);
/* on the H6 only, before usb_h6_add(), with 100 ms or more in between: usb_h6_power_on() takes longer */
void usb_h6_power_on_ehci(void);

/* the stick's size in 512-byte sectors, 0 without one */
uint32_t usb_h6_disk_sectors(void);

/* a Wi-Fi adapter was found; its registers, and a wait, for wifi_h6.c */
int usb_h6_wifi_present(void);
/* 0 with none; another number each time one has been set up */
uint32_t usb_h6_wifi_generation(void);
int usb_h6_wifi_reg(void *ctx, int write, uint16_t addr, void *buf, int len);
void usb_h6_wifi_wait(void *ctx, uint32_t us);
int usb_h6_wifi_out_pipes(void);
int usb_h6_wifi_chip(void);                 /* H6_WIFI_8188EU or H6_WIFI_8188CUS */
uint64_t usb_h6_wifi_now(void *ctx);
int usb_h6_wifi_receive(void *ctx, const uint8_t **data, uint32_t timeout_us);
void usb_h6_wifi_sent(uint32_t *done, uint32_t *failed, int *code);
int usb_h6_wifi_send(void *ctx, int pipe, const uint8_t *data, int length);

/*
 * The network adapter plugged in, by the name it gives itself: which 0 Ethernet, 1 Wi-Fi. *supported: 0 for one
 * there is no driver for, whose numbers follow its name. 0 with none.
 */
const char *usb_h6_adapter(int which, int *supported);
/* and where it is: "socket 1", "internal socket" or "hub, port N" */
void usb_h6_adapter_where(int which, char out[24]);

/* read or write sectors; waits until it is done. 0, or -1 */
int usb_h6_disk(uint32_t lba, uint32_t count, void *data, int write);

/* have the stick store what it still holds in itself. 0, or -1 when it would not (many have nothing to store) */
int usb_h6_disk_flush(void);
/* how many writes have been asked for, done or waiting */
uint32_t usb_h6_writes(void);
/* call often */
void usb_h6_queue_idle(void);

/* handle what has arrived; returns at once */
void usb_h6_poll(void);

/* bring up or tear down whatever usb_h6_poll() noticed came or went since the last call; never called from
   usb_h6_poll() itself, since enumerating a new device waits on usb_h6_poll() in turn */
void usb_h6_service_ports(void);

/* the board's sockets sit behind a hub with no status-change pipe of its own queued yet: its ports are asked for
   directly, a few times a second. Never called from usb_h6_poll(), for the same reason as usb_h6_service_ports(). */
void usb_h6_service_hubs(void);

/* on the H6 only, before usb_h6_init(): power, clocks and PHY. The registers it uses must be mapped. */
void usb_h6_power_on(void);

/* provided by the user of the driver, called from usb_h6_poll() */
void usb_h6_mouse(int buttons, int dx, int dy);
void usb_h6_wheel(int notches);             /* away from the user above zero; may be left out */
void usb_h6_keyboard(const uint8_t report[8]);
/* pad: 0 and up, in the order found; state: all that it holds down now (PAD_* of pad_h6.h) */
void usb_h6_pad(int pad, uint16_t state);

#endif
