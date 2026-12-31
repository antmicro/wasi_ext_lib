/*
 * Copyright (c) 2026 Antmicro <www.antmicro.com>
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef WASI_POSIX_SIGNAL_H
#define WASI_POSIX_SIGNAL_H
#pragma push_macro("__wasilibc_unmodified_upstream")
#define __wasilibc_unmodified_upstream 1
#include_next <signal.h>
#pragma pop_macro("__wasilibc_unmodified_upstream")
/* arch flags that wasi-libc's bits/signal.h leaves out */
#ifndef SA_RESTART
#define SA_NOCLDSTOP 1
#define SA_NOCLDWAIT 2
#define SA_SIGINFO 4
#define SA_ONSTACK 0x08000000
#define SA_RESTART 0x10000000
#define SA_NODEFER 0x40000000
#define SA_RESETHAND 0x80000000
#endif

#endif
