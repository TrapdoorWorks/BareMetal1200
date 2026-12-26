/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * What net_lwip.c offers beyond net_host.h: the machine's settings and the time.
 */
#ifndef NET_LWIP_H
#define NET_LWIP_H

#include <stdint.h>

#include "net.h"

/*
 * The network settings of the configuration in use. Call it before the first Amiga reset and whenever they change;
 * until the first call there is no LAN. From the machine's loop, as everything here.
 */
void h6_net_configure(const net_config_t *config);
/* 1 once after each time received from NTP: seconds since 1978 in the given zone, for h6_rtc_set() */
int h6_net_time(int minutes_east_of_utc, uint32_t *amiga_seconds);

#endif
