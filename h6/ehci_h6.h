/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The EHCI controllers (the H6's USB 2 ones, behind the leftmost socket and the internal one by the floppy drive):
 * root ports, and transfers on endpoints. usb_h6.c does everything that is about the devices. No interrupts.
 *
 * High-speed devices, and slower ones behind a high-speed hub. A slower device straight in the socket would need the
 * controller's OHCI companion, which there is no driver for yet.
 */

#ifndef EHCI_H6_H
#define EHCI_H6_H

#include <stdint.h>

#define EHCI_BUSES      4           /* 0 and 1 the EHCI controllers, 2 and 3 their OHCI companions */
#define OHCI_BUS        2
#define EHCI_DEVICES    8           /* on both buses together; numbered from 0 */

/* from usb_h6.c: memory the controller and the CPU see the same way, zeroed; 0 when there is none */
uintptr_t usb_h6_dma(uint32_t size, uint32_t align);
void usb_h6_poll(void);

/* forget both controllers: the memory they used is being handed out anew */
void ehci_h6_forget_all(void);
/* reset the controller at these registers and start it. Its bus number, or -1 */
int ehci_h6_add(uintptr_t regs);
/* then its companion, the OHCI controller of the same socket. Its bus number, or -1 */
int ehci_h6_add_companion(uintptr_t regs);

int ehci_h6_ports(int bus);                         /* 0 for a bus not added */
int ehci_h6_port_changed(int bus, int port);        /* 1 once when something came or went */
int ehci_h6_port_connected(int bus, int port);
int ehci_h6_port_enabled(int bus, int port);      /* a disconnect turns this off */
uint32_t ehci_h6_port_status(int bus, int port);    /* PORTSC, for the log */
uint32_t ehci_h6_state(int bus);                    /* likewise the controller's USBSTS */
int ehci_h6_port_reset(int bus, int port);          /* the speed of what is enabled there (1 full, 2 low, 3 high), or 0 */

/* a device and its endpoint 0. speed: as usb_h6.c numbers them (1 full, 2 low, 3 high); tt: the high-speed hub a
   slower device is behind. Called again when the address or the packet size is known. 0 when there is no room */
int ehci_h6_device(int dev, int bus, int address, int speed, int packet0, int tt_address, int tt_port);
void ehci_h6_close(int dev);
/* an endpoint other than 0. dci: 2 * number + 1 for IN. interrupt: else bulk */
int ehci_h6_open(int dev, int dci, int packet, int interrupt);

/* queue a transfer; does not wait. What ehci_h6_poll() will name it, or 0 when there is no room */
uintptr_t ehci_h6_submit(int dev, int dci, uintptr_t buffer, uint32_t length);
uintptr_t ehci_h6_control(int dev, uint64_t setup, uintptr_t buffer, uint32_t length);
/* after a failure: drop what is queued and start the endpoint afresh */
void ehci_h6_reset_pipe(int dev, int dci);

/* report what has ended. code: xHCI's completion codes (1 success, 4 transaction error, 6 stall, 13 short) */
void ehci_h6_poll(void (*done)(int dev, int dci, int code, uintptr_t id, uint32_t asked, uint32_t left));

#endif
