#ifndef FEATHEROS_DROPBEAR_NETINET_IP_H
#define FEATHEROS_DROPBEAR_NETINET_IP_H

/* The libc has no netinet/ip.h; Dropbear only sets these type-of-service bits, which the stack ignores. */
#define IPTOS_LOWDELAY 0x10
#define IPTOS_THROUGHPUT 0x08

#endif
