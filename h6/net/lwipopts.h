/* lwIP 2.2.1 options for BareMetal1200: no OS, IPv4 only, raw API, everything in static memory. */
#ifndef LWIPOPTS_H
#define LWIPOPTS_H

/* ---- system ---- */
#define NO_SYS                          1
#define SYS_LIGHTWEIGHT_PROT            0       /* one lock around the whole stack: net_port.h */
#define LWIP_NETCONN                    0
#define LWIP_SOCKET                     0       /* net.h is the socket layer */
#define LWIP_ERRNO_STDINCLUDE           0

/* ---- memory: static arrays only ---- */
#ifdef NET_TEST_HEAP                            /* tests only: lets AddressSanitizer see into the pools */
#define MEM_LIBC_MALLOC                 1
#define MEMP_MEM_MALLOC                 1
#else
#define MEM_LIBC_MALLOC                 0
#define MEMP_MEM_MALLOC                 0
#endif
#define MEM_ALIGNMENT                   8
#define MEM_SIZE                        (1024 * 1024)

#include "net_config.h"

#define MEMP_NUM_TCP_PCB                (NET_SOCKETS + NET_PENDING + NET_HALF_OPEN + 24)
#define MEMP_NUM_TCP_PCB_LISTEN         NET_SOCKETS
#define MEMP_NUM_UDP_PCB                (NET_SOCKETS + 7)       /* DHCP, DNS (4), SNTP, mDNS */
#define MEMP_NUM_RAW_PCB                2
#define MEMP_NUM_TCP_SEG                (NET_SOCKETS * TCP_SND_QUEUELEN)
#define MEMP_NUM_PBUF                   128
#define MEMP_NUM_REASSDATA              4
#define MEMP_NUM_ARP_QUEUE              16
#define PBUF_POOL_SIZE                  256
#define PBUF_POOL_BUFSIZE               LWIP_MEM_ALIGN_SIZE(1514 + ETH_PAD_SIZE)

/* ---- protocols ---- */
#define LWIP_IPV4                       1
#define LWIP_IPV6                       0
#define LWIP_ARP                        1
#define ARP_TABLE_SIZE                  16
#define ARP_QUEUEING                    1
#define ETH_PAD_SIZE                    2       /* the IP header lands on a multiple of four */
#define LWIP_ICMP                       1       /* ping replies */
#define LWIP_BROADCAST_PING             0
#define LWIP_MULTICAST_PING             0
#define LWIP_RAW                        0
#define LWIP_UDP                        1
#define LWIP_TCP                        1
#define IP_FORWARD                      0
#define IP_REASSEMBLY                   1
#define IP_REASS_MAX_PBUFS              16
#define IP_FRAG                         1

#define LWIP_DHCP                       1
#define LWIP_DHCP_GET_NTP_SRV           1
#define LWIP_DHCP_MAX_NTP_SERVERS       2
#define LWIP_DNS                        1
#define DNS_MAX_SERVERS                 2
#define DNS_TABLE_SIZE                  8
#define DNS_MAX_NAME_LENGTH             256
#define LWIP_DNS_SECURE                 7       /* random id and source port, no duplicate queries */

/* ---- TCP ---- */
#define TCP_MSS                         1460
#define TCP_WND                         (16 * TCP_MSS)  /* also each socket's receive ring */
#define TCP_SND_BUF                     (16 * TCP_MSS)
#define TCP_SND_QUEUELEN                (4 * TCP_SND_BUF / TCP_MSS)
#define TCP_SNDLOWAT                    (TCP_SND_BUF / 4)
#define LWIP_TCP_KEEPALIVE              1
#define TCP_LISTEN_BACKLOG              1
#define TCP_OVERSIZE                    TCP_MSS
#define TCP_QUEUE_OOSEQ                 1
#define TCP_OOSEQ_MAX_BYTES             TCP_WND
#define TCP_OOSEQ_MAX_PBUFS             12
#define SO_REUSE                        1
#define TCP_MSL                         30000UL

/* ---- interfaces ---- */
#define LWIP_SINGLE_NETIF               0
#define LWIP_HAVE_LOOPIF                1       /* 127.0.0.1 for Amiga programs */
#define LWIP_NETIF_LOOPBACK             1
#define LWIP_LOOPBACK_MAX_PBUFS         64
#define LWIP_NETIF_HOSTNAME             1
#define LWIP_NETIF_LINK_CALLBACK        0
#define LWIP_NETIF_STATUS_CALLBACK      0

/* ---- checksums ---- */
#define LWIP_CHKSUM_ALGORITHM           3

/* ---- SNTP (lwIP's client) ---- */
#define SNTP_SERVER_DNS                 1
#define SNTP_MAX_SERVERS                3       /* 0: the configured name; 1, 2: what DHCP gave */
#define SNTP_CHECK_RESPONSE             2
#define SNTP_STARTUP_DELAY              0
#define SNTP_UPDATE_DELAY               3600000
void net_ntp_received(unsigned int unix_seconds, unsigned int microseconds);
#define SNTP_SET_SYSTEM_TIME_US(sec, us) net_ntp_received((sec), (us))
/* what goes out as our time is only ever used to recognise the answer: random, so that it cannot be guessed */
unsigned int net_random(void);
#define SNTP_GET_SYSTEM_TIME(sec, us)   do { (sec) = net_random(); (us) = net_random() % 1000000u; } while (0)
#define MEMP_NUM_SYS_TIMEOUT            (LWIP_NUM_SYS_TIMEOUT_INTERNAL + 16)    /* SNTP, and mDNS's several */

/* ---- mDNS: name.local, answered without the router's help ---- */
#define LWIP_IGMP                       1
#define MEMP_NUM_IGMP_GROUP             4
#define LWIP_MDNS_RESPONDER             1
#define LWIP_NUM_NETIF_CLIENT_DATA      1
#define MDNS_MAX_SERVICES               1

/* ---- randomness and sequence numbers ---- */
unsigned int net_random(void);
#define LWIP_RAND()                     ((u32_t)net_random())
#define LWIP_HOOK_FILENAME              "net_hooks.h"
#define LWIP_HOOK_TCP_ISN               net_tcp_isn

/* ---- statistics (memory use; the tests look for leaks) ---- */
#define LWIP_STATS                      1
#define LWIP_STATS_DISPLAY              0
#define MEM_STATS                       1
#define MEMP_STATS                      1
#define SYS_STATS                       0

#endif
