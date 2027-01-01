/*
 * Copyright (c) 2026 Antmicro <www.antmicro.com>
 *
 * SPDX-License-Identifier: Apache-2.0
 */
/* The part of the Linux input interface that jswasi supports */
#ifndef WASI_POSIX_LINUX_INPUT_H
#define WASI_POSIX_LINUX_INPUT_H
#include <linux/input-event-codes.h>
#include <linux/types.h>
#include <sys/time.h>

struct input_event {
    struct timeval time;
#define input_event_sec time.tv_sec
#define input_event_usec time.tv_usec
    uint16_t type;
    uint16_t code;
    int32_t value;
};

struct input_id {
    uint16_t bustype;
    uint16_t vendor;
    uint16_t product;
    uint16_t version;
};

struct input_absinfo {
    int32_t value;
    int32_t minimum;
    int32_t maximum;
    int32_t fuzz;
    int32_t flat;
    int32_t resolution;
};

#define EV_VERSION 0x010001

#define ID_BUS 0
#define ID_VENDOR 1
#define ID_PRODUCT 2
#define ID_VERSION 3
#define BUS_USB 0x03
#define BUS_VIRTUAL 0x06

/* The macros _IOR and _IOW of wasi_ext_lib are different from Linux */
#define WASI_POSIX_EVIOCG(request, size)                                       \
    ((int)(2U << 30 | (unsigned)(size) << 16 | 0x45 << 8 | (request)))
#define WASI_POSIX_EVIOCS(request, size)                                       \
    ((int)(1U << 30 | (unsigned)(size) << 16 | 0x45 << 8 | (request)))
#define EVIOCGVERSION WASI_POSIX_EVIOCG(0x01, sizeof(int))
#define EVIOCGID WASI_POSIX_EVIOCG(0x02, sizeof(struct input_id))
#define EVIOCGREP WASI_POSIX_EVIOCG(0x03, sizeof(unsigned int[2]))
#define EVIOCGNAME(len) WASI_POSIX_EVIOCG(0x06, len)
#define EVIOCGPHYS(len) WASI_POSIX_EVIOCG(0x07, len)
#define EVIOCGUNIQ(len) WASI_POSIX_EVIOCG(0x08, len)
#define EVIOCGPROP(len) WASI_POSIX_EVIOCG(0x09, len)
#define EVIOCGKEY(len) WASI_POSIX_EVIOCG(0x18, len)
#define EVIOCGLED(len) WASI_POSIX_EVIOCG(0x19, len)
#define EVIOCGSND(len) WASI_POSIX_EVIOCG(0x1a, len)
#define EVIOCGSW(len) WASI_POSIX_EVIOCG(0x1b, len)
#define EVIOCGBIT(ev, len) WASI_POSIX_EVIOCG(0x20 + (ev), len)
#define EVIOCGABS(abs)                                                         \
    WASI_POSIX_EVIOCG(0x40 + (abs), sizeof(struct input_absinfo))
#define EVIOCGRAB WASI_POSIX_EVIOCS(0x90, sizeof(int))
#define EVIOCSCLOCKID WASI_POSIX_EVIOCS(0xa0, sizeof(int))
#endif
