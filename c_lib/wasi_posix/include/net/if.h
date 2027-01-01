/*
 * Copyright (c) 2026 Antmicro <www.antmicro.com>
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef _NET_IF_H
#define _NET_IF_H
#include <sys/socket.h>

#ifdef __cplusplus
extern "C" {
#endif
#define IF_NAMESIZE 16
#define IFNAMSIZ IF_NAMESIZE
unsigned if_nametoindex(const char *);
char *if_indextoname(unsigned, char *);
struct ifreq {
    char ifr_name[IFNAMSIZ];
    struct sockaddr ifr_addr;
};
#ifdef __cplusplus
}
#endif
#endif
