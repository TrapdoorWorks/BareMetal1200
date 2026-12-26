/* between net.c and net_sock.c; the lock is held for all of these */
#ifndef NET_INT_H
#define NET_INT_H

#include <stdint.h>

#include "net.h"

uint32_t net_now_ms(void);
int net_lan_up(void);                   /* the configuration has a LAN and it has an address */
int net_is_local(uint32_t ip);          /* one of our addresses, or loopback */

void net_sock_init(void);
void net_sock_sweep(void);              /* after anything that runs lwIP: forget PCBs it has let go of */
void net_sock_tick(void);
void net_sock_abort_all(void);
int net_sock_count(void);

#endif
