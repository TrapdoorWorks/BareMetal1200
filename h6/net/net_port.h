/*
 * What the network stack needs from the machine it runs on, apart from the Ethernet driver (net_frame.h).
 * net_port_h6.c is the bare metal version, tests/ has the PC's.
 */
#ifndef NET_PORT_H
#define NET_PORT_H

#include <stdint.h>

/* one lock around the whole stack: every public call in net.h takes it, so calls may come from any core */
void net_port_lock(void);
void net_port_unlock(void);
/* a count that changes quickly and unpredictably, mixed into the random numbers (the CPU's cycle counter) */
uint64_t net_port_entropy(void);
/* milliseconds since some start; may wrap (only h6/net_lwip.c asks) */
uint32_t net_port_ms(void);
void net_port_message(const char *msg);
/* a failed assertion inside lwIP: must not return */
__attribute__((noreturn)) void net_port_panic(const char *msg, const char *file, int line);

#endif
