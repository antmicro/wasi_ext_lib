/*
 * Copyright (c) 2026 Antmicro <www.antmicro.com>
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef WASI_POSIX_FCNTL_H
#define WASI_POSIX_FCNTL_H
#include_next <fcntl.h>
#ifndef F_DUPFD
#define F_DUPFD 0
#endif
#ifndef F_DUPFD_CLOEXEC
#define F_DUPFD_CLOEXEC 1030
#endif
/* The kernel has no asynchronous I/O, the flag has no effect */
#ifndef O_ASYNC
#define O_ASYNC 0
#define FASYNC O_ASYNC
#endif
#ifndef F_SETOWN
#define F_SETOWN 8
#define F_GETOWN 9
#endif
#ifndef O_NDELAY
#define O_NDELAY O_NONBLOCK
#endif
#ifndef FNDELAY
#define FNDELAY O_NONBLOCK
#endif
/* Only open() of this library uses it */
#undef O_NOCTTY
#define O_NOCTTY 0x00200000
#endif
