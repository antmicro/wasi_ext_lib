/*
 * Copyright (c) 2026 Antmicro <www.antmicro.com>
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef _SYSLOG_H
#define _SYSLOG_H
/* there is no log */
#define LOG_ERR 3
#define LOG_INFO 6
#define LOG_DAEMON 24
#define LOG_PID 1
static inline void openlog(const char *name, int options, int facility) {}
static inline void syslog(int priority, const char *format, ...) {}
static inline void closelog(void) {}
#endif
