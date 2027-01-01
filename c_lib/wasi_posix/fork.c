/*
 * Copyright (c) 2026 Antmicro <www.antmicro.com>
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * fork() that returns in the child, for programs that are converted with
 * wasm-opt --asyncify. See README.md.
 *
 * The kernel can copy the memory of a process, but not its WebAssembly stack.
 * Asyncify can save this stack in the memory (unwind) and restore it (rewind):
 * fork() saves it and all functions return to run(). This one copies the
 * process, and both processes restore the stack and continue in fork().
 */
#include <errno.h>
#include <signal.h>
#include <stdint.h>
#include <stdlib.h>
#include <unistd.h>

#define ASYNCIFY(name)                                                         \
    __attribute__((import_module("asyncify"), import_name(#name))) void        \
        asyncify_##name
ASYNCIFY(start_unwind)(void *);
ASYNCIFY(stop_unwind)(void);
ASYNCIFY(start_rewind)(void *);
ASYNCIFY(stop_rewind)(void);

/* wasm-opt changes only functions that can call fork(), directly or through a
 * pointer. A function that calls stop_unwind() ends the chain of calls. */
void wasi_posix_call_handler(const struct sigaction *, int);
int __real___main_void(void);

/* The stack of C data (__stack_pointer) is in the memory, but its pointer is
 * not */
void *wasi_posix_get_sp(void);
void wasi_posix_set_sp(void *);
__asm__(".globaltype __stack_pointer, i32\n"
        ".globl wasi_posix_get_sp\n"
        ".type wasi_posix_get_sp,@function\n"
        "wasi_posix_get_sp:\n"
        ".functype wasi_posix_get_sp () -> (i32)\n"
        "global.get __stack_pointer\n"
        "end_function\n"
        ".globl wasi_posix_set_sp\n"
        ".type wasi_posix_set_sp,@function\n"
        "wasi_posix_set_sp:\n"
        ".functype wasi_posix_set_sp (i32) -> ()\n"
        "local.get 0\n"
        "global.set __stack_pointer\n"
        "end_function\n");

extern char __stack_high;

static _Thread_local enum { STOPPED, RUNNING, UNWINDING, REWINDING } state;
/* Asyncify writes the stack from `next` to `end` */
static _Thread_local struct {
    char *next, *end;
} saved;
static _Thread_local char *buffer;
static _Thread_local void *sp;
static _Thread_local char *handler_sp;
static _Thread_local pid_t pid;
static _Thread_local int error;

static _Thread_local void (*child_function)(void *);
static _Thread_local void *child_argument;

static int enter(void) {
    if (child_function == NULL)
        return __real___main_void();
    child_function(child_argument);
    return 0;
}

static void rewind_stack(void) {
    state = REWINDING;
    asyncify_start_rewind(&saved);
    wasi_posix_set_sp(sp);
}

static int run(void);

/* This is the child. The frames of the functions between this one and enter()
 * are overwritten, so they must not have data in the memory. */
static void continue_child(void *unused) {
    pid = 0;
    rewind_stack();
    exit(run());
}

static int run(void) {
    for (;;) {
        int result = enter();
        if (state != UNWINDING)
            return result;
        asyncify_stop_unwind();
        pid = wasi_posix_fork(continue_child, NULL);
        error = errno;
        rewind_stack();
    }
}

int __wrap___main_void(void) {
    state = RUNNING;
    return run();
}
/* The child of wasi_posix_fork() */
void wasi_posix_call_child(void (*child)(void *), void *arg) {
    if (child == continue_child) {
        child(arg);
        return;
    }
    child_function = child;
    child_argument = arg;
    state = RUNNING;
    handler_sp = NULL;
    run();
}

void wasi_posix_call_handler(const struct sigaction *a, int s) {
    char *outer = handler_sp;
    handler_sp = wasi_posix_get_sp();
    if (a->sa_flags & SA_SIGINFO) {
        siginfo_t i = {.si_signo = s};
        a->sa_sigaction(s, &i, NULL);
    } else
        a->sa_handler(s);
    handler_sp = outer;
    if (s < 0)
        asyncify_stop_unwind(); /* never called, see above */
}

pid_t fork(void) {
    if (state == REWINDING) {
        asyncify_stop_rewind();
        state = RUNNING;
        free(buffer);
        if (pid < 0)
            errno = error;
        return pid;
    }
    char *here = sp = wasi_posix_get_sp();
    /* A handler can also end with longjmp(), then the stack is above it */
    if (handler_sp && here > handler_sp)
        handler_sp = NULL;
    /* Before main(), in functions of atexit(), in signal handlers and in other
     * threads */
    if (state != RUNNING || handler_sp) {
        errno = ENOSYS;
        return -1;
    }
    size_t size = 256 * 1024 + 4 * (&__stack_high - here);
    if ((buffer = malloc(size)) == NULL)
        return -1;
    saved.next = buffer;
    saved.end = buffer + size;
    state = UNWINDING;
    asyncify_start_unwind(&saved);
    return 0;
}
