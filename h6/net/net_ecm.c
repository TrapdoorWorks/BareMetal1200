/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * net_frame.h on the two adapters: the CDC-ECM driver (h6/ecm_h6.h) while its cable is in, and otherwise Wi-Fi
 * (h6/wifi_h6.h) once a network has been joined. The drivers want one sender and one receiver: the stack's calls are
 * one at a time (net_port.h, and under Emu68 the machine's lock as well), which gives that.
 */
#include "ecm_h6.h"
#include "net_frame.h"
#include "wifi_h6.h"

static int cable(void)
{
    return ecm_h6_present() && ecm_h6_link() != 0;              /* -1, not told, counts as up */
}

static int over_air(void)
{
    return !cable() && h6_wifi_joined();
}

int net_eth_send(const void *frame, uint32_t length)
{
    if (over_air())
        return h6_wifi_send(frame, (int)length);
    return ecm_h6_send(frame, length) ? -1 : 0;
}

uint32_t net_eth_recv(void *buf, uint32_t max)
{
    int n;

    if (over_air()) {
        n = h6_wifi_receive(buf, (int)max);
    } else {
        /* Wi-Fi is kept joined while the cable is in use: its handshakes are answered, the rest dropped */
        static uint8_t dropped[1514];
        h6_wifi_receive(dropped, sizeof dropped);
        n = ecm_h6_receive(buf, max);
    }
    return n > 0 ? (uint32_t)n : 0;
}

void net_eth_mac(uint8_t mac[6])
{
    if (over_air())
        h6_wifi_address(mac);
    else
        ecm_h6_mac(mac);
}

int net_eth_link(void)
{
    static int was = -1;
    int air = over_air(), link = air || cable();

    /* a change of adapter is a link going and coming, so that the address is asked for afresh */
    if (link && was >= 0 && was != air) {
        was = -1;
        return 0;
    }
    if (link)
        was = air;
    return link;
}
