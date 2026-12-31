/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * The network API (api/api.c) on this machine: see api_h6.c
 */
#ifndef API_H6_H
#define API_H6_H

#include <stdint.h>

/* at power on, after the USB and the network: the API is on only with usable network settings on the stick */
void h6_api_start(void);
/* each turn of the machine's loop, with the chips' lock held, before h6_menu_poll() */
void h6_api_poll(void);
/* 1 with no connection being answered: the servers may be closed and opened again */
int h6_api_idle(void);
/* start_h6.c, after h6_api_poll(): takes up what has been changed in the network settings */
void h6_access_poll(void);

/* start_h6.c: a byte of the Amiga's chip or fast memory, or 0 for any other address */
const volatile uint8_t *h6_amiga_ram(uint32_t address);

#endif
