/*
 * Copyright (c) 2026 Antmicro <www.antmicro.com>
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef WASI_POSIX_UNISTD_H
#define WASI_POSIX_UNISTD_H
#pragma push_macro("__wasilibc_unmodified_upstream")
#define __wasilibc_unmodified_upstream 1
#include_next <unistd.h>
#pragma pop_macro("__wasilibc_unmodified_upstream")

#include <wasi_posix.h>
#endif
