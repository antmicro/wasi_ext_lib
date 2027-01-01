/*
 * Copyright (c) 2026 Antmicro <www.antmicro.com>
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef WASI_POSIX_SYS_KLOG_H
#define WASI_POSIX_SYS_KLOG_H
#ifdef __cplusplus
extern "C" {
#endif
/* Types: 3 reads all messages, 4 also clears them, 5 only clears them, and 10 is
 * the size of the buffer. Others have no effect. */
int klogctl(int type, char *buffer, int size);
#ifdef __cplusplus
}
#endif
#endif
