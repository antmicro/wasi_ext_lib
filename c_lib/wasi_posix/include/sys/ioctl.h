/*
 * Copyright (c) 2026 Antmicro <www.antmicro.com>
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef WASI_POSIX_SYS_IOCTL_H
#define WASI_POSIX_SYS_IOCTL_H
#include_next <sys/ioctl.h>
/* wasi-libc has other numbers */
#undef FIONREAD
#undef FIONBIO
#include <termios.h>
#endif
