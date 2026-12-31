/*
 * Copyright (c) 2026 Antmicro <www.antmicro.com>
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef WASI_POSIX_STDIO_H
#define WASI_POSIX_STDIO_H
#include_next <stdio.h>
FILE *popen(const char *, const char *);
int pclose(FILE *);
#endif
