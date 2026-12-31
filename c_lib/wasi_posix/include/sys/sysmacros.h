/*
 * Copyright (c) 2026 Antmicro <www.antmicro.com>
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef _SYS_SYSMACROS_H
#define _SYS_SYSMACROS_H
/* jswasi layout, see MKDEV in wasi_ext_lib.h */
#define major(d) ((unsigned)((d) >> 20))
#define minor(d) ((unsigned)((d) & 0xfffff))
#define makedev(a, b) (((dev_t)(a) << 20) | (b))
#endif
