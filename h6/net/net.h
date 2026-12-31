/*
 * The network: lwIP on the ARM side, and a non-blocking socket layer for a later bsdsocket.library bridge.
 *
 * Nothing here blocks. Every call takes the stack's lock itself and may come from any core. ns_poll() does the work:
 * call it in a loop (a millisecond or less apart keeps throughput up). Nothing calls back into the caller: after
 * ns_poll() or any other call, ns_take_events() says which sockets have something new, and ns_ready() what.
 *
 * IPv4 addresses are plain numbers, 0xC0A80102 for 192.168.1.2 (in memory on this big-endian machine, the same bytes
 * as sin_addr on the Amiga). Ports are plain numbers too.
 *
 * Calls return 0 or a count, or minus an error number. The numbers are those of BSD 4.4 and so of bsdsocket.library's
 * errno: the bridge can pass them on.
 */
#ifndef NET_H
#define NET_H

#include <stdint.h>

#include "net_config.h"

#define NS_EINTR               4
#define NS_EBADF               9
#define NS_EINVAL              22
#define NS_EMFILE              24
#define NS_EPIPE               32
#define NS_EWOULDBLOCK         35
#define NS_EINPROGRESS         36
#define NS_EALREADY            37
#define NS_EDESTADDRREQ        39
#define NS_EMSGSIZE            40
#define NS_EPROTOTYPE          41
#define NS_EOPNOTSUPP          45
#define NS_EADDRINUSE          48
#define NS_EADDRNOTAVAIL       49
#define NS_ENETDOWN            50
#define NS_ENETUNREACH         51
#define NS_ECONNABORTED        53
#define NS_ECONNRESET          54
#define NS_ENOBUFS             55
#define NS_EISCONN             56
#define NS_ENOTCONN            57
#define NS_ETIMEDOUT           60
#define NS_ECONNREFUSED        61
#define NS_EHOSTUNREACH        65

/* ---- the machine's side ---------------------------------------------------------------------------------------- */

typedef struct {
    int      lan;               /* 0: the configuration says None; the interface stays down, loopback works */
    int      dhcp;              /* 1: DHCP; 0: the four below */
    uint32_t ip, mask, gateway;
    uint32_t dns[2];            /* with DHCP, non-zero entries override the server's */
    char     hostname[32];      /* sent with DHCP; "" is "a1200" */
    char     ntp[64];           /* NTP server, name or address; "" takes DHCP's; "-" turns NTP off */
} net_config_t;

/* once. "now" is in milliseconds, only ever goes up, and may wrap; seed is anything that differs between starts */
void ns_init(const net_config_t *config, uint64_t seed, uint32_t now_ms);
/* new settings. Connections on an address that goes away are aborted */
void ns_configure(const net_config_t *config);
/* another time server, as net_config_t's ntp; connections stay */
void ns_ntp(const char *server);
/* take in received frames and run the timers */
void ns_poll(uint32_t now_ms);

typedef struct {
    int      lan, link, up;     /* up: there is an address */
    int      dhcp;
    uint8_t  mac[6];
    uint32_t ip, mask, gateway, dns[2];
    uint32_t rx_frames, tx_frames, rx_dropped, tx_failed, syn_evicted;
    int      sockets;           /* open ones */
} net_status_t;

void ns_status(net_status_t *status);

/* the time from NTP, UTC seconds since 1970: 0, or -NS_EWOULDBLOCK while none has been received */
int ns_time(uint32_t *unix_seconds);
/* 1 once after each time received, for setting the Amiga's clock */
int ns_time_take(void);
/* local seconds since 1978-01-01, as h6_rtc_set() and the Amiga count: NTP has no time zone, the caller says it */
uint32_t ns_time_amiga(uint32_t unix_seconds, int minutes_east_of_utc);

/* look a name up (a dotted address answers at once): 0 and *ip, or -NS_EINPROGRESS (call again later, same name),
 * -NS_EHOSTUNREACH (no such name, or no answer), -NS_ENOBUFS (too many lookups going), -NS_EINVAL, -NS_ENETDOWN */
int ns_resolve(const char *name, uint32_t *ip);
/* goes up each time a lookup that said -NS_EINPROGRESS finishes */
uint32_t ns_lookups_done(void);

/* ---- sockets --------------------------------------------------------------------------------------------------- */

#define NS_STREAM      1       /* SOCK_STREAM */
#define NS_DGRAM       2       /* SOCK_DGRAM */

/* 0 to NET_SOCKETS - 1, or -NS_EMFILE, -NS_ENOBUFS, -NS_EINVAL */
int ns_socket(int type);
int ns_close(int s);
/* the socket is the machine's own, not the Amiga's: ns_reset_sockets() leaves it, and what it accepts */
int ns_keep(int s);
/* close everything but those: the Amiga was reset */
void ns_reset_sockets(void);

int ns_bind(int s, uint32_t ip, uint16_t port);                /* ip 0: any; port 0: pick one */
int ns_listen(int s, int backlog);                             /* backlog: 1 to NET_PENDING */
int ns_accept(int s, uint32_t *ip, uint16_t *port);            /* a new socket, or -NS_EWOULDBLOCK */
/* TCP: -NS_EINPROGRESS, then NS_WR when done; ns_error() or another ns_connect() says how it went.
 * UDP: sets where ns_send() goes and whose datagrams are taken */
int ns_connect(int s, uint32_t ip, uint16_t port);

#define NS_PEEK        1
int ns_send(int s, const void *data, uint32_t length);         /* bytes taken, maybe fewer than length */
int ns_recv(int s, void *data, uint32_t length, int flags);    /* 0: the other end has closed */
int ns_sendto(int s, const void *data, uint32_t length, uint32_t ip, uint16_t port);
int ns_recvfrom(int s, void *data, uint32_t length, int flags, uint32_t *ip, uint16_t *port);

#define NS_SHUT_RD     0
#define NS_SHUT_WR     1
#define NS_SHUT_RDWR   2
int ns_shutdown(int s, int how);

#define NS_RD          1       /* ns_recv() or ns_accept() will not say -NS_EWOULDBLOCK */
#define NS_WR          2       /* ns_send() will take something, or a connect has finished (either way) */
#define NS_EX          4       /* an error is waiting: ns_error() */
uint32_t ns_ready(int s);      /* 0 for a socket that is not open */
/* one bit per socket (bit 0 = socket 0) for those where something has happened since the last call */
uint32_t ns_take_events(void);
/* what it was, for one socket, and forget it: more to read or accept, room to send, a connect over, the other end's
 * close, an error */
#define NS_EV_READ      1u
#define NS_EV_WRITE     2u
#define NS_EV_CONNECT   4u
#define NS_EV_CLOSE     8u
#define NS_EV_ERROR     16u
uint32_t ns_events(int s);
/* SO_ERROR: the waiting error as a positive number, or 0; it is cleared */
int ns_error(int s);
/* FIONREAD: bytes to read (TCP), or the size of the next datagram */
int ns_available(int s);

int ns_getsockname(int s, uint32_t *ip, uint16_t *port);
int ns_getpeername(int s, uint32_t *ip, uint16_t *port);

#define NS_OPT_NODELAY         1
#define NS_OPT_KEEPALIVE       2       /* on by default for TCP */
#define NS_OPT_REUSEADDR       3       /* on by default for TCP, so a server can restart at once */
#define NS_OPT_LINGER0         4       /* close() resets the connection */
int ns_setopt(int s, int option, int value);
int ns_getopt(int s, int option);

#endif
