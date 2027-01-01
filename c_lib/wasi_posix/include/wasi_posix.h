/*
 * Copyright (c) 2026 Antmicro <www.antmicro.com>
 *
 * SPDX-License-Identifier: Apache-2.0
 */
/* Process model of POSIX on top of jswasi, see README.md */
#ifndef WASI_POSIX_H
#define WASI_POSIX_H

#include <setjmp.h>
#include <sys/types.h>
#include <sys/sysinfo.h> /* programs include it only if __linux__ is defined */

#ifdef __cplusplus
extern "C" {
#endif

struct timeval;
struct timespec;

/* vfork() must expand in the frame of the caller: that frame is alive when
 * exec*() or _exit() in the "child" jumps back and returns the pid. */
jmp_buf *wasi_posix_vfork_enter(void);
pid_t wasi_posix_vfork_pid(void);
#define vfork() (setjmp(*wasi_posix_vfork_enter()) ? wasi_posix_vfork_pid() : 0)

/* Start a copy of the process that calls child(arg) and exits when the function
 * returns. Returns the pid, or -1 and sets errno. The child has a copy of the
 * memory, so pointers to data on the stack of the parent are valid in it. */
pid_t wasi_posix_fork(void (*child)(void *), void *arg);

int settimeofday(const struct timeval *, const void *);
int clock_settime(clockid_t, const struct timespec *);
int sched_getaffinity(pid_t, size_t, void *);
char *ttyname(int);
char *getpass(const char *);
char *getlogin(void);
void tzset(void);

#ifdef __cplusplus
}
#endif
#endif
