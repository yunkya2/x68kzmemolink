#ifndef _LWIPOPTS_H
#define _LWIPOPTS_H

// Generally you would define your own explicit list of lwIP options
// (see https://www.nongnu.org/lwip/2_1_x/group__lwip__opts.html)
//
// This example uses a common include to avoid repetition
#include "lwipopts_examples_common.h"

/* Socket callers and lwIP share the toolchain errno values and storage. */
#ifdef LWIP_PROVIDE_ERRNO
#undef LWIP_PROVIDE_ERRNO
#endif
#define LWIP_ERRNO_STDINCLUDE 1

#if PICO_RP2350
/* Sixteen service sockets plus SMB sessions and DHCP/DNS headroom. */
#undef MEM_SIZE
#define MEM_SIZE (64 * 1024)
#undef PBUF_POOL_SIZE
#define PBUF_POOL_SIZE 48
#undef MEMP_NUM_TCP_SEG
#define MEMP_NUM_TCP_SEG 128
#define MEMP_NUM_TCP_PCB 24
#define MEMP_NUM_TCP_PCB_LISTEN 16
#define MEMP_NUM_UDP_PCB 20
#define MEMP_NUM_RAW_PCB 16
#define MEMP_NUM_NETCONN 32
#endif

#define LWIP_SO_RCVBUF 1
#define LWIP_TIMEVAL_PRIVATE 0
#if !NO_SYS
#define TCPIP_THREAD_STACKSIZE 4096
#define DEFAULT_THREAD_STACKSIZE 1024
#define DEFAULT_RAW_RECVMBOX_SIZE 8
#define TCPIP_MBOX_SIZE 8
//#define LWIP_TIMEVAL_PRIVATE 0

#define DEFAULT_UDP_RECVMBOX_SIZE TCPIP_MBOX_SIZE
#define DEFAULT_TCP_RECVMBOX_SIZE 16
#define DEFAULT_ACCEPTMBOX_SIZE TCPIP_MBOX_SIZE

// not necessary, can be done either way
#define LWIP_TCPIP_CORE_LOCKING_INPUT 1
#endif

#endif
