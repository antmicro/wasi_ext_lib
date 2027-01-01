/*
 * Copyright (c) 2026 Antmicro <www.antmicro.com>
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef _SYS_STATFS_H
#define _SYS_STATFS_H
#include <sys/statvfs.h>

#ifdef __cplusplus
extern "C" {
#endif
struct statfs {
    unsigned long f_type, f_bsize;
    fsblkcnt_t f_blocks, f_bfree, f_bavail;
    fsfilcnt_t f_files, f_ffree;
    unsigned long f_namelen, f_frsize;
};
int statfs(const char *, struct statfs *);
#ifdef __cplusplus
}
#endif
#endif
