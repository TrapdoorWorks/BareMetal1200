/*
 * What the network stack needs from the Ethernet driver. The driver provides these four functions.
 *
 * A frame is destination MAC, source MAC, type, payload: 14 to 1514 bytes, no FCS, no padding needed from the stack
 * (a driver whose hardware does not pad short frames to 60 bytes does that itself).
 *
 * All four are called only from inside ns_poll(), ns_init() and the socket calls, always with the stack's lock
 * (net_port.h) held, so never two at once. None may wait.
 */
#ifndef NET_FRAME_H
#define NET_FRAME_H

#include <stdint.h>

#define NET_FRAME_MAX 1514

/* queue a copy of the frame: 0, or -1 if there is no room (the frame is then lost; TCP sends it again) */
int net_eth_send(const void *frame, uint32_t length);
/* the next received frame into buf: its length, or 0 if there is none. One longer than max is to be dropped */
uint32_t net_eth_recv(void *buf, uint32_t max);
/* the adapter's address; asked at ns_init() and again whenever the link comes up */
void net_eth_mac(uint8_t mac[6]);
/* 1 while there is an adapter with a link */
int net_eth_link(void);

#endif
