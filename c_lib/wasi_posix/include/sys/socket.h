/*
 * Copyright (c) 2026 Antmicro <www.antmicro.com>
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef WASI_POSIX_SYS_SOCKET_H
#define WASI_POSIX_SYS_SOCKET_H
#include <sys/types.h>
/* The one from wasi-libc is smaller than struct sockaddr_un */
#define __wasilibc___struct_sockaddr_storage_h
#include <__typedef_sa_family_t.h>
struct sockaddr_storage {
    __attribute__((aligned(16))) sa_family_t ss_family;
    char __ss_data[126];
};
#include_next <sys/socket.h>

#ifdef __cplusplus
extern "C" {
#endif
#ifndef SOCK_RAW
#define SOCK_RAW 3
#define SOCK_RDM 4
#define SOCK_SEQPACKET 7 /* 5 is SOCK_DGRAM in wasi-libc */
#endif
#ifndef SO_REUSEADDR
#define SO_REUSEADDR 2
#endif
#ifndef SO_BROADCAST
#define SO_BROADCAST 6
#endif
#ifndef SO_KEEPALIVE
#define SO_KEEPALIVE 9
#endif
int socket(int, int, int);
int connect(int, const struct sockaddr *, socklen_t);
int bind(int, const struct sockaddr *, socklen_t);
int listen(int, int);
int setsockopt(int, int, int, const void *, socklen_t);
int socketpair(int, int, int, int[2]);
ssize_t sendmsg(int, const struct msghdr *, int);
ssize_t recvmsg(int, struct msghdr *, int);
#ifndef SO_ERROR
#define SO_ERROR 4
#endif
#ifndef SO_SNDBUF
#define SO_SNDBUF 7
#define SO_RCVBUF 8
#endif
#ifndef SO_PEERCRED
#define SO_PEERCRED 17
#endif
#ifndef SOMAXCONN
#define SOMAXCONN 128
#endif
#ifndef MSG_CTRUNC
#define MSG_CTRUNC 0x0008
#endif
#ifndef MSG_DONTWAIT
#define MSG_DONTWAIT 0x0040
#endif
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0x4000
#endif
#ifndef MSG_CMSG_CLOEXEC
#define MSG_CMSG_CLOEXEC 0x40000000
#endif
#ifndef AF_LOCAL
#define AF_LOCAL AF_UNIX
#endif
#ifndef PF_UNIX
#define PF_UNIX AF_UNIX
#define PF_LOCAL AF_UNIX
#endif

/* Control messages */
#ifndef SCM_RIGHTS
#define SCM_RIGHTS 1
struct cmsghdr {
    socklen_t cmsg_len;
    int cmsg_level;
    int cmsg_type;
};
#define CMSG_ALIGN(n) (((n) + sizeof(size_t) - 1) & ~(sizeof(size_t) - 1))
#define CMSG_LEN(n) (CMSG_ALIGN(sizeof(struct cmsghdr)) + (n))
#define CMSG_SPACE(n) (CMSG_ALIGN(sizeof(struct cmsghdr)) + CMSG_ALIGN(n))
#define CMSG_DATA(c) ((unsigned char *)((struct cmsghdr *)(c) + 1))
#define CMSG_FIRSTHDR(m)                                                       \
    ((size_t)(m)->msg_controllen >= sizeof(struct cmsghdr)                     \
         ? (struct cmsghdr *)(m)->msg_control                                  \
         : (struct cmsghdr *)0)
#define CMSG_NXTHDR(m, c)                                                      \
    ((c)->cmsg_len < sizeof(struct cmsghdr) ||                                 \
             CMSG_ALIGN((c)->cmsg_len) + sizeof(struct cmsghdr) >              \
                 (size_t)((char *)(m)->msg_control + (m)->msg_controllen -     \
                          (char *)(c))                                         \
         ? (struct cmsghdr *)0                                                 \
         : (struct cmsghdr *)((char *)(c) + CMSG_ALIGN((c)->cmsg_len)))
#endif
#endif
#ifndef WASI_POSIX_SYS_SOCKET_H2
#define WASI_POSIX_SYS_SOCKET_H2
int getsockname(int, struct sockaddr *, socklen_t *);
int getpeername(int, struct sockaddr *, socklen_t *);
ssize_t sendto(int, const void *, size_t, int, const struct sockaddr *,
               socklen_t);
ssize_t recvfrom(int, void *, size_t, int, struct sockaddr *, socklen_t *);
#ifdef __cplusplus
}
#endif
#endif
