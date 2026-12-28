/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The OHCI controllers: the companions of the EHCI ones, which take over a socket when a full- or low-speed device
 * (a mouse, a keyboard, a gamepad) is straight in it. ehci_h6.c passes calls on here for their buses, so usb_h6.c
 * uses both through ehci_h6.h. The calls are those of that file.
 */

#ifndef OHCI_H6_H
#define OHCI_H6_H

#include <stdint.h>

#include "ehci_h6.h"

void ohci_h6_forget_all(void);
int ohci_h6_add(uintptr_t regs);                    /* its own bus number, or -1 */

int ohci_h6_ports(int bus);
int ohci_h6_port_changed(int bus, int port);
int ohci_h6_port_connected(int bus, int port);
int ohci_h6_port_enabled(int bus, int port);
uint32_t ohci_h6_port_status(int bus, int port);
int ohci_h6_port_reset(int bus, int port);          /* the speed (1 full, 2 low), or 0 */

int ohci_h6_device(int dev, int bus, int address, int speed, int packet0);
void ohci_h6_close(int dev);
int ohci_h6_open(int dev, int dci, int packet, int interrupt);
uintptr_t ohci_h6_submit(int dev, int dci, uintptr_t buffer, uint32_t length);
uintptr_t ohci_h6_control(int dev, uint64_t setup, uintptr_t buffer, uint32_t length);
void ohci_h6_reset_pipe(int dev, int dci);
void ohci_h6_poll(void (*done)(int dev, int dci, int code, uintptr_t id, uint32_t asked, uint32_t left));

#endif
