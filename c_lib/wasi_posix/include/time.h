/*
 * Copyright (c) 2027 Antmicro <www.antmicro.com>
 *
 * SPDX-License-Identifier: Apache-2.0
 */
/* Other headers include <time.h> again to get some of its types */
#include_next <time.h>
#if defined(CLOCK_MONOTONIC) && !defined(CLOCK_THREAD_CPUTIME_ID)
#ifdef __cplusplus
extern "C" {
#endif
extern const struct __clockid _CLOCK_PROCESS_CPUTIME_ID;
extern const struct __clockid _CLOCK_THREAD_CPUTIME_ID;
#define CLOCK_PROCESS_CPUTIME_ID (&_CLOCK_PROCESS_CPUTIME_ID)
#define CLOCK_THREAD_CPUTIME_ID (&_CLOCK_THREAD_CPUTIME_ID)
#ifdef __cplusplus
}
#endif
#endif
