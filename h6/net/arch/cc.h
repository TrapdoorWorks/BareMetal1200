/* lwIP's view of this compiler and machine: AArch64 big-endian, freestanding, next to no libc. */
#ifndef NET_ARCH_CC_H
#define NET_ARCH_CC_H

#include <limits.h>
#include <stddef.h>
#include <stdint.h>

/* some C libraries' limits.h names SSIZE_MAX and leaves the type to unistd.h; lwIP wants both or neither */
typedef __PTRDIFF_TYPE__ ssize_t;
#ifndef SSIZE_MAX
#define SSIZE_MAX __PTRDIFF_MAX__
#endif

#ifndef BYTE_ORDER
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
#define BYTE_ORDER BIG_ENDIAN
#else
#define BYTE_ORDER LITTLE_ENDIAN
#endif
#endif

#define LWIP_NO_INTTYPES_H      1
#define X8_F                    "02x"
#define U16_F                   "u"
#define S16_F                   "d"
#define X16_F                   "x"
#define U32_F                   "u"
#define S32_F                   "d"
#define X32_F                   "x"
#define SZT_F                   "lu"

#define LWIP_NO_CTYPE_H         1
#define LWIP_NO_UNISTD_H        1

#define PACK_STRUCT_STRUCT      __attribute__((packed))
#define PACK_STRUCT_BEGIN
#define PACK_STRUCT_END
#define PACK_STRUCT_FIELD(x)    x

/* messages and failed assertions go to whoever hosts the stack (net_port.h) */
void net_port_message(const char *msg);
__attribute__((noreturn)) void net_port_panic(const char *msg, const char *file, int line);
#define LWIP_PLATFORM_DIAG(x)   do { } while (0)
#define LWIP_PLATFORM_ASSERT(x) net_port_panic(x, __FILE__, __LINE__)

#endif
