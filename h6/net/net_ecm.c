/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * net_frame.h on the CDC-ECM driver (h6/ecm_h6.h). The driver wants one sender and one receiver: the stack's calls are
 * one at a time (net_port.h, and under Emu68 the machine's lock as well), which gives that.
 */
#include "ecm_h6.h"
#include "net_frame.h"

int net_eth_send(const void *frame, uint32_t length)
{
    return ecm_h6_send(frame, length) ? -1 : 0;
}

uint32_t net_eth_recv(void *buf, uint32_t max)
{
    int n = ecm_h6_receive(buf, max);

    return n > 0 ? (uint32_t)n : 0;
}

void net_eth_mac(uint8_t mac[6])
{
    ecm_h6_mac(mac);
}

int net_eth_link(void)
{
    return ecm_h6_present() && ecm_h6_link() != 0;      /* -1, not told, counts as up */
}
