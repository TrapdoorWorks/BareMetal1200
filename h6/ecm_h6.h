/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * A USB Ethernet adapter in its CDC-ECM configuration (made for the Realtek RTL8153, 0bda:8153, configuration 2):
 * Ethernet frames in and out. One adapter. Nothing here is particular to the chip.
 *
 * Two sides, which may run on different cores:
 *
 *   The network side (an lwIP port) uses ecm_h6_send(), ecm_h6_receive(), ecm_h6_link(), ecm_h6_mac() and
 *   ecm_h6_stats(). It never touches the USB controller: frames go through two queues in memory, each with one writer
 *   and one reader. So exactly one core (or one context) may send, and exactly one may receive.
 *
 *   The USB side is usb_h6.c, which finds the adapter, hands it to ecm_h6_attach() and from then on calls
 *   ecm_h6_complete() and ecm_h6_service() from usb_h6_poll(). Frames queued by ecm_h6_send() leave at the next poll,
 *   and frames arrive only while something polls.
 *
 * An lwIP port, roughly:
 *
 *   netif_init:   if (!ecm_h6_present()) return ERR_IF;
 *                 ecm_h6_probe(0); ecm_h6_mac(netif->hwaddr); netif->mtu = ECM_H6_MTU;
 *   linkoutput:   pbuf_copy_partial(p, buf, p->tot_len, 0); return ecm_h6_send(buf, p->tot_len) ? ERR_MEM : ERR_OK;
 *   main loop:    while ((n = ecm_h6_receive(buf, sizeof buf)) > 0) { copy into a pbuf; netif->input(pbuf, netif); }
 *                 and follow ecm_h6_link() with netif_set_link_up() / _down(); treat -1 (not told) as up.
 *
 * Frames are whole Ethernet frames without the checksum: destination, source, type, data; at most ECM_H6_FRAME_MAX
 * bytes. Short ones are padded with zeros to 60 bytes on the way out.
 */

#ifndef ECM_H6_H
#define ECM_H6_H

#include <stdint.h>

#define ECM_H6_MTU          1500
#define ECM_H6_FRAME_MAX    1514
#define ECM_H6_RX_QUEUE     32          /* received frames held until ecm_h6_receive() takes them; a power of two */
#define ECM_H6_TX_QUEUE     16          /* frames waiting to leave; a power of two */

/* ---- the network side ------------------------------------------------------------------------------------------- */

struct ecm_h6_stats {
    int present;                /* an adapter was found and set up */
    int link;                   /* 1 up, 0 down, -1 the adapter has not said */
    int dead;                   /* given up after errors, until the next start */
    uint8_t mac[6];
    uint32_t tx_frames;         /* frames the adapter took */
    uint32_t tx_dropped;        /* not queued, too long or too short, or lost to an error */
    uint32_t rx_frames;         /* frames that arrived from the adapter, taken by ecm_h6_receive() or not */
    uint32_t rx_dropped;        /* of those, thrown away: the queue was full (nobody is reading), or a bad length */
    uint32_t errors;            /* USB transfers that failed */
    uint32_t down_mbps, up_mbps;    /* as the adapter reports them, 0 when it has not */
};

int ecm_h6_present(void);
int ecm_h6_link(void);
void ecm_h6_mac(uint8_t mac[6]);
void ecm_h6_stats(struct ecm_h6_stats *stats);

/* queue one frame; 0, or -1 when there is no adapter, the length is wrong or the queue is full. The data is copied. */
int ecm_h6_send(const void *frame, uint32_t length);

/*
 * Take the oldest received frame. Returns its length, or 0 when there is none. A frame longer than size is thrown away
 * and counted in rx_dropped.
 */
int ecm_h6_receive(void *frame, uint32_t size);

/*
 * For trying the adapter out before there is a network stack: while on, one ARP probe for the link-local address
 * 169.254.77.77 is broadcast when the adapter is set up and each time the link comes up, so tx_frames moves. It claims
 * no address. Off at first; an IP stack leaves it off.
 */
void ecm_h6_probe(int on);

/* ---- the USB side ------------------------------------------------------------------------------------------------ */

enum { ECM_PIPE_IN, ECM_PIPE_OUT, ECM_PIPE_INT, ECM_PIPES };

/* what the descriptors of one configuration say about its ECM function */
struct ecm_h6_config {
    uint8_t config_value;       /* for SET_CONFIGURATION */
    uint8_t comm_interface, data_interface, data_alternate;
    uint8_t mac_string;         /* the string descriptor with the address */
    uint8_t in_address, out_address, int_address;       /* endpoint addresses; int_address 0: none */
    uint8_t in_burst, out_burst, int_interval;
    uint16_t in_packet, out_packet, int_packet;
    uint16_t max_segment;
};

struct ecm_h6_usb {
    void *device;
    /* a control transfer to endpoint 0, waiting for it; the bytes moved, or -1. Only from ecm_h6_attach(). */
    int (*control)(void *device, int reqtype, int request, int value, int index, void *data, int length);
    /* have the controller set up the endpoints that config names; 0, or -1. Only from ecm_h6_attach(). */
    int (*open)(void *device, const struct ecm_h6_config *config);
    /* memory for transfers, aligned (a power of two), zeroed; NULL when there is none */
    void *(*dma_alloc)(void *device, uint32_t size, uint32_t align);
    /* queue one transfer of length bytes (0 too) on a pipe; does not wait. ecm_h6_complete() reports it. */
    void (*submit)(void *device, int pipe, void *buffer, uint32_t length);
    /*
     * A transfer on the pipe failed: get the endpoint going again and forget what was queued on it. Does not wait;
     * ecm_h6_recovered() reports the result.
     */
    void (*recover)(void *device, int pipe);
};

/* look through one configuration descriptor, all of it, for a CDC ECM function. 1 and *config filled in, or 0 */
int ecm_h6_parse(const uint8_t *descriptor, int length, struct ecm_h6_config *config);

/* forget the adapter; before looking for devices */
void ecm_h6_reset(void);

/* the configuration has been selected: set the adapter up and start receiving. 0, or -1 */
int ecm_h6_attach(const struct ecm_h6_usb *usb, const struct ecm_h6_config *config);

/* the oldest transfer queued on the pipe has ended: ok or not, and the bytes moved */
void ecm_h6_complete(int pipe, int ok, uint32_t length);
void ecm_h6_recovered(int pipe, int ok);

/* send what is queued; returns at once */
void ecm_h6_service(void);

#endif
