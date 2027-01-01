/*
 * Copyright (c) 2026 Antmicro <www.antmicro.com>
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef _PTY_H
#define _PTY_H
#include <sys/ioctl.h>
#include <termios.h>

#ifdef __cplusplus
extern "C" {
#endif
int openpty(int *, int *, char *, const struct termios *,
            const struct winsize *);
/* Always fails, use openpty() and login_tty() in wasi_posix_fork() */
pid_t forkpty(int *, char *, const struct termios *, const struct winsize *);
#ifdef __cplusplus
}
#endif
#endif
