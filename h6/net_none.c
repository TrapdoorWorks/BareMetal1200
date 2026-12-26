/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * No network: net_host.h for as long as there is no TCP/IP stack to build in. net_present() says so, the board for
 * bsdsocket.library is then not offered, and nothing else here is reached. The stack's file takes this one's place.
 */
#include "net_host.h"

int net_present(void) { return 0; }
void net_reset(void) {}
void net_poll(void) {}
uint32_t net_time_ms(void) { return 0; }
int net_socket(int type) { (void)type; return -NET_ENETDOWN; }
void net_close(int h) { (void)h; }
int net_bind(int h, const net_addr_t *a) { (void)h; (void)a; return -NET_ENETDOWN; }
int net_listen(int h, int backlog) { (void)h; (void)backlog; return -NET_ENETDOWN; }
int net_accept(int h, net_addr_t *peer) { (void)h; (void)peer; return -NET_ENETDOWN; }
int net_connect(int h, const net_addr_t *a) { (void)h; (void)a; return -NET_ENETDOWN; }
int32_t net_send(int h, const void *data, uint32_t len, const net_addr_t *to)
{
    (void)h; (void)data; (void)len; (void)to;
    return -NET_ENETDOWN;
}
int32_t net_recv(int h, void *data, uint32_t len, uint32_t flags, net_addr_t *from)
{
    (void)h; (void)data; (void)len; (void)flags; (void)from;
    return -NET_ENETDOWN;
}
int net_shutdown(int h, int how) { (void)h; (void)how; return -NET_ENETDOWN; }
unsigned net_ready(int h) { (void)h; return 0; }
int net_error(int h) { (void)h; return 0; }
uint32_t net_available(int h) { (void)h; return 0; }
int net_name(int h, int peer, net_addr_t *a) { (void)h; (void)peer; (void)a; return -NET_ENETDOWN; }
int net_setopt(int h, int option, int value) { (void)h; (void)option; (void)value; return -NET_ENETDOWN; }
int net_getopt(int h, int option, int *value) { (void)h; (void)option; (void)value; return -NET_ENETDOWN; }
uint32_t net_local_address(void) { return 0; }
const char *net_hostname(void) { return "a1200"; }
int net_resolve(const char *name, uint32_t *addr) { (void)name; (void)addr; return -NET_TRY_AGAIN; }
int net_reverse(uint32_t addr, char *name, uint32_t size) { (void)addr; (void)name; (void)size; return -NET_HOST_NOT_FOUND; }
