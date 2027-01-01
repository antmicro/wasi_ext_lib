/*
 * Copyright (c) 2026 Antmicro <www.antmicro.com>
 *
 * SPDX-License-Identifier: Apache-2.0
 */
/* Force-included first. Lets the signal.h/unistd.h shims open the wasi-libc
 * guard without a second definition of the types that wasi-libc defines in its
 * own way. */
#ifndef WASI_POSIX_PRE_H
#define WASI_POSIX_PRE_H
#ifndef __ASSEMBLER__
/* wasi-libc has a 1-byte placeholder sigset_t; signals need 64 bits */
#define __wasilibc___typedef_sigset_t_h
typedef unsigned long long sigset_t;
#define __DEFINED_sigset_t
#include <__typedef_time_t.h>
#include <__typedef_suseconds_t.h>
#include <__struct_timeval.h>
#include <__struct_timespec.h>
#include <__struct_iovec.h>
#define __DEFINED_time_t
#define __DEFINED_suseconds_t
#define __DEFINED_struct_timeval
#define __DEFINED_struct_timespec
#define __DEFINED_struct_iovec
#ifdef __WASI_POSIX_DYNAMIC__
/* Shared libraries can not use the thread-local variable of ld-jswasi.so */
#include <errno.h>
#undef errno
#ifdef __cplusplus
extern "C"
#endif
int *__errno_location(void);
#define errno (*__errno_location())
#endif
#endif
#endif
