/*
 * Copyright (c) 2026 Antmicro <www.antmicro.com>
 *
 * SPDX-License-Identifier: Apache-2.0
 */
/* This is not in wasi_posix.c, because programs with shared libraries that use
 * fork() need their own copy: wasm-opt does not convert ld-jswasi.so. */
#include <errno.h>
#include <pty.h>
#include <unistd.h>
#include <utmp.h>

pid_t forkpty(int *master, char *name, const struct termios *t,
              const struct winsize *w) {
    int slave;
    if (openpty(master, &slave, name, t, w))
        return -1;
    pid_t pid = fork();
    if (pid == 0) {
        close(*master);
        login_tty(slave);
        return 0;
    }
    int e = errno;
    close(slave);
    if (pid < 0)
        close(*master);
    errno = e;
    return pid;
}
