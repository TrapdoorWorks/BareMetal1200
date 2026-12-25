/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * A small USB host driver: an xHCI controller, hubs, and the boot protocol of keyboards and mice. See usb_h6.c.
 */

#ifndef USB_H6_H
#define USB_H6_H

#include <stdint.h>

/*
 * xhci: the controller's registers. dma: memory the controller and the CPU see the same way (uncached), 4 KB aligned,
 * with the same address for both. Returns the number of keyboards and mice found. Takes a few seconds.
 */
int usb_h6_init(uintptr_t xhci, uintptr_t dma, uint32_t dma_size);

/* handle what has arrived; returns at once */
void usb_h6_poll(void);

/* on the H6 only, before usb_h6_init(): power, clocks and PHY. The registers it uses must be mapped. */
void usb_h6_power_on(void);

/* provided by the user of the driver, called from usb_h6_poll() */
void usb_h6_mouse(int buttons, int dx, int dy);
void usb_h6_keyboard(const uint8_t report[8]);

#endif
