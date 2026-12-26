/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * What bsdsocket.library (h6/bsd_h6.c) needs of a TCP/IP stack. The stack implements these; bsd_h6.c does everything
 * that is particular to the Amiga (blocking calls, WaitSelect, signals, descriptor tables, passing sockets on).
 *
 * The rules:
 *  - Nothing here blocks. A call that cannot be done at once says so.
 *  - All calls are made one at a time (under the machine's lock), from either core. A stack that runs on a core of its
 *    own has to hand them across itself.
 *  - Errors are negative numbers with the BSD values below, which are AmigaOS's. They are not lwIP's: translate.
 *  - Addresses and ports are plain numbers, not byte arrays: 192.168.0.1 is 0xc0a80001, port 23 is 23.
 *  - Buffers are ordinary memory (the Amiga's, or bsd_h6.c's): copy in or out before returning.
 *  - What changes on a socket is reported with h6_bsd_event(), and the end of a name lookup with h6_bsd_resolved(),
 *    both only from within net_poll() (or from within another call here), never from an interrupt or another core.
 */
#ifndef NET_HOST_H
#define NET_HOST_H

#include <stdint.h>

/* errors, returned negated */
#define NET_EBADF               9
#define NET_ENOMEM              12
#define NET_EACCES              13
#define NET_EINVAL              22
#define NET_EMFILE              24
#define NET_EPIPE               32
#define NET_EWOULDBLOCK         35
#define NET_EINPROGRESS         36
#define NET_EALREADY            37
#define NET_EDESTADDRREQ        39
#define NET_EMSGSIZE            40
#define NET_ENOPROTOOPT         42
#define NET_EPROTONOSUPPORT     43
#define NET_EOPNOTSUPP          45
#define NET_EADDRINUSE          48
#define NET_EADDRNOTAVAIL       49
#define NET_ENETDOWN            50
#define NET_ENETUNREACH         51
#define NET_ECONNABORTED        53
#define NET_ECONNRESET          54
#define NET_ENOBUFS             55
#define NET_EISCONN             56
#define NET_ENOTCONN            57
#define NET_ESHUTDOWN           58
#define NET_ETIMEDOUT           60
#define NET_ECONNREFUSED        61
#define NET_EHOSTUNREACH        65

/* name lookup failures, returned negated (netdb.h's h_errno) */
#define NET_HOST_NOT_FOUND      1
#define NET_TRY_AGAIN           2
#define NET_NO_RECOVERY         3
#define NET_NO_DATA             4

typedef struct {
    uint32_t addr;
    uint16_t port;
} net_addr_t;

enum { NET_TCP = 1, NET_UDP = 2, NET_RAW_ICMP = 3 };    /* NET_RAW_ICMP may be refused */

/* net_ready(): how things stand now */
#define NET_READABLE    1u      /* data, the other end's close, a waiting connection or an error: recv/accept answers */
#define NET_WRITABLE    2u      /* connected (or UDP) with room to send; or the connection has failed or is shut */
#define NET_EXCEPT      4u      /* out-of-band data; a stack without it never says so */

/* h6_bsd_event(): what has just happened */
#define NET_EV_READ     1u      /* more data, or one more connection to accept */
#define NET_EV_WRITE    2u      /* room to send again */
#define NET_EV_CONNECT  4u      /* net_connect() is over, well or badly (net_error says) */
#define NET_EV_CLOSE    8u      /* the other end closed */
#define NET_EV_ERROR    16u     /* reset, time out and the like */

/* net_recv() and net_send() flags */
#define NET_PEEK        1u      /* leave what is read where it is */

/*
 * Options, all one int. NET_OPT_LINGER: -1 off (close sends what is left in the background), else seconds, and 0 means
 * close with a reset. A stack may accept and ignore any of these, and should answer the ones it keeps.
 */
enum {
    NET_OPT_REUSEADDR = 1, NET_OPT_KEEPALIVE, NET_OPT_BROADCAST, NET_OPT_LINGER, NET_OPT_NODELAY, NET_OPT_SNDBUF,
    NET_OPT_RCVBUF, NET_OPT_TTL, NET_OPT_TOS, NET_OPT_MAXSEG
};

/*
 * 1 if the machine is set up to have networking (the configuration says LAN): only then is the board offered to the
 * Amiga. Asked at each Amiga reset. It is not "the link is up" or "DHCP has answered": without either the Amiga still
 * gets the library, and calls fail with NET_ENETDOWN or NET_ENETUNREACH until they can work.
 */
int net_present(void);
/* the Amiga was reset: drop every socket (with a reset) and lookup. The link and our address stay as they are */
void net_reset(void);
/*
 * Let the stack work, and report events. Called from the machine's loop all the time, whether or not the Amiga has the
 * library (so ping and DHCP go on), and therefore must return quickly.
 */
void net_poll(void);
/* a clock in milliseconds; it may wrap around */
uint32_t net_time_ms(void);

/* a new socket of that kind: a handle of 0 or more, or a negated error. Handles must be below NET_HANDLES */
#define NET_HANDLES     128
int net_socket(int type);
/* the handle is free at once; a TCP connection is closed (and finished off) in the background */
void net_close(int h);
int net_bind(int h, const net_addr_t *a);
int net_listen(int h, int backlog);
/* a new handle, or -NET_EWOULDBLOCK */
int net_accept(int h, net_addr_t *peer);
/* TCP: 0, or -NET_EINPROGRESS and then NET_EV_CONNECT. UDP: sets the peer, 0 */
int net_connect(int h, const net_addr_t *a);
/*
 * How many bytes were taken (TCP may take fewer than asked), or an error: -NET_EWOULDBLOCK no room now, -NET_EPIPE
 * shut for sending, -NET_ENOTCONN. to is 0 but for UDP to a named address.
 */
int32_t net_send(int h, const void *data, uint32_t len, const net_addr_t *to);
/* how many bytes, 0 for the other end's close (TCP), or an error. from may be 0. UDP: the rest of a datagram is lost */
int32_t net_recv(int h, void *data, uint32_t len, uint32_t flags, net_addr_t *from);
/* how: 0 no more receiving, 1 no more sending, 2 both */
int net_shutdown(int h, int how);
unsigned net_ready(int h);
/* the error waiting on the socket (a positive number, 0 for none), and forget it */
int net_error(int h);
/* bytes that can be read without waiting */
uint32_t net_available(int h);
/* the socket's own address (peer 0) or the other end's (peer 1) */
int net_name(int h, int peer, net_addr_t *a);
int net_setopt(int h, int option, int value);
int net_getopt(int h, int option, int *value);

/* ours, for gethostid and gethostname; 0 while there is none */
uint32_t net_local_address(void);
const char *net_hostname(void);
/*
 * Look a name up (not a dotted number). 0 and *addr when it is known; -NET_EINPROGRESS while it is being asked for, then
 * h6_bsd_resolved() and the caller asks again; or a negated NET_HOST_NOT_FOUND and so on. The answer, good or bad, has
 * to be kept for that next call, and several names may be being looked up at once. A lookup that gets no answer has to
 * fail in the end (NET_TRY_AGAIN): the Amiga program waits for as long as this says in progress.
 */
int net_resolve(const char *name, uint32_t *addr);
/* the same the other way round, name_size bytes of room. A stack without reverse DNS answers -NET_HOST_NOT_FOUND */
int net_reverse(uint32_t addr, char *name, uint32_t name_size);

/* provided by bsd_h6.c, for the stack to call */
void h6_bsd_event(int h, unsigned events);
void h6_bsd_resolved(void);

#endif
