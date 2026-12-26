/* Sizes shared by lwipopts.h and the socket layer. */
#ifndef NET_CONFIG_H
#define NET_CONFIG_H

#define NET_SOCKETS     32      /* what the caller can have open (ns_take_events() is one bit each) */
#define NET_PENDING     16      /* connected but not yet accept()ed, over all listeners */
#define NET_HALF_OPEN   32      /* SYN received, handshake not finished; beyond this the oldest is dropped */

#endif
