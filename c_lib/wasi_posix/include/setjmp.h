/*
 * Copyright (c) 2026 Antmicro <www.antmicro.com>
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef WASI_POSIX_SETJMP_H
#define WASI_POSIX_SETJMP_H
#include_next <setjmp.h>
/* a jump out of a signal handler does not restore the blocked signals */
#undef sigsetjmp
#undef siglongjmp
#define sigsetjmp(env, save) setjmp(env)
#define siglongjmp(env, val) longjmp(env, val)
#endif
