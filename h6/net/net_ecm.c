/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * net_frame.h on the two adapters: the CDC-ECM driver (h6/ecm_h6.h) or Wi-Fi (h6/wifi_h6.h), whichever the settings
 * screen says. With nothing said there, or with the adapter it names not plugged in: the cable while it is in, and otherwise Wi-Fi once a network has been joined. The drivers want one sender and one receiver: the stack's calls are
 * one at a time (net_port.h, and under Emu68 the machine's lock as well), which gives that.
 */
#include "ecm_h6.h"
#include "net_frame.h"
#include "usb_h6.h"
#include "wifi_h6.h"

static int choice;               /* 0 not said, 1 Ethernet, 2 Wi-Fi */

void h6_link_choose(int which)
{
    choice = which;
}

/* which adapter is in use: 0 none, 1 Ethernet, 2 Wi-Fi. The preferred one while it is plugged in; otherwise whichever is
 * there, a cable with a link first. The preference is not changed by what is plugged in */
int h6_link_now(void)
{
    int eth = ecm_h6_present(), up = eth && ecm_h6_link() != 0;          /* -1, not told, counts as up */
    int air = usb_h6_wifi_present();

    if (choice == 1 && eth)
        return 1;
    if (choice == 2 && air)
        return 2;
    return up ? 1 : air ? 2 : eth ? 1 : 0;
}

static int cable(void)
{
    return h6_link_now() == 1 && ecm_h6_link() != 0;
}

int h6_link_wants_wifi(void)
{
    int now = h6_link_now();

    return now == 2 || !now;
}

static int over_air(void)
{
    return h6_link_now() != 1 && !cable() && h6_wifi_joined();
}

int net_eth_send(const void *frame, uint32_t length)
{
    if (over_air())
        return h6_wifi_send(frame, (int)length);
    if (h6_link_now() == 2)
        return -1;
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
        n = h6_link_now() == 2 ? 0 : ecm_h6_receive(buf, max);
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
