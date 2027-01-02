/*
 * Copyright (c) 2026 Antmicro <www.antmicro.com>
 *
 * SPDX-License-Identifier: Apache-2.0
 */
/* The main program of ld-jswasi.so. It has all functions of the C and C++
 * library. The kernel starts it for programs with shared libraries, and its
 * dynamic linker (the functions of jswasi_dl) connects the other modules. */
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <wasi_posix.h>

#define IMPORT(name) __attribute__((import_module("jswasi_dl"), import_name(name)))
/* Link the libraries of the program and run its main function */
IMPORT("start") int dl_start(int argc, char **argv);
/* A handle, 0 after an error, or -1 if another library is necessary first */
IMPORT("open") int dl_open(const void *data, size_t size, const char *name);
/* Handle of a library that is there already, or 0 */
IMPORT("find") int dl_find(const char *name);
/* Address of a symbol, or 0 */
IMPORT("symbol") void *dl_symbol(int handle, const char *name, int *is_found);
/* Text of the last error, or name of the library that is necessary first */
IMPORT("message") void dl_message(char *buffer, size_t size);

/* Add a user to a library. A permanent library stays in memory. */
IMPORT("retain") void dl_retain(int handle, int is_permanent);
/* Remove a user, returns 0 if the handle is wrong */
IMPORT("release") int dl_release(int handle);
/* Handle of a library without users, or 0 */
IMPORT("unused") int dl_unused(void);
IMPORT("close") void dl_close(int handle);
/* Handle of a library that dlopen() opened and that has the data or function, or 0 */
IMPORT("owner") int dl_owner(const void *data);
IMPORT("function_owner") int dl_function_owner(void (*function)(void));
/* For fork(), see below */
enum { FORK_IMPOSSIBLE, FORK_POSSIBLE, FORK_RETURNED };
IMPORT("fork") int dl_fork(void);
IMPORT("unwind") void dl_unwind(void);
IMPORT("continue") int dl_continue(void);

/* For src/dynamic-linker.ts of jswasi, which has the names of these fields. Other
 * threads check the first one, the number of changes. */
int __dl_state[4];
/* Thread-local variables of each library and its serial number */
static _Thread_local struct {
    void *data;
    int serial;
} tls[256];
void *__dl_tls(void) { return tls; }

/* A thread ends: release them after the destructors of other data, which can use
 * them */
static pthread_key_t tls_key;
static void free_tls(void *count) {
    if ((intptr_t)count < PTHREAD_DESTRUCTOR_ITERATIONS) {
        pthread_setspecific(tls_key, (char *)count + 1);
        return;
    }
    for (int i = 0; i < 256; i++)
        free(tls[i].data);
    memset(tls, 0, sizeof tls);
}
void __dl_thread_start(void) { pthread_setspecific(tls_key, (void *)1); }

/* ---- fork ----
 * All modules between main() and fork() are converted with Asyncify, which can
 * save their stacks in the memory and restore them. See also fork.c: here the
 * dynamic linker does the work of run(). */
struct {
    char *next, *end;
    void *sp;
    int argc;
    char **argv;
    void (*child)(void *);
    void *child_argument;
} __dl_fork;
static char *fork_buffer;
static pid_t fork_pid;
static int fork_error;

void *wasi_posix_get_sp(void);
__asm__(".globaltype __stack_pointer, i32\n"
        ".globl wasi_posix_get_sp\n"
        ".type wasi_posix_get_sp,@function\n"
        "wasi_posix_get_sp:\n"
        ".functype wasi_posix_get_sp () -> (i32)\n"
        "global.get __stack_pointer\n"
        "end_function\n");
extern char __stack_high;

/* The frames of the functions that start this one are overwritten, so they must
 * not have data in the memory */
static void continue_child(void *unused) {
    fork_pid = 0;
    exit(dl_continue());
}
/* The linker calls it when the stack is saved */
void __dl_copy_process(void) {
    fork_pid = wasi_posix_fork(continue_child, NULL);
    fork_error = errno;
}
void wasi_posix_call_child(void (*child)(void *), void *argument) {
    if (child == continue_child) {
        child(argument);
        return;
    }
    __dl_fork.next = NULL;
    __dl_fork.child = child;
    __dl_fork.child_argument = argument;
    dl_continue();
}

/* This function must not have a frame in the memory */
pid_t fork(void) {
    switch (dl_fork()) {
    case FORK_RETURNED:
        free(fork_buffer);
        if (fork_pid < 0)
            errno = fork_error;
        return fork_pid;
    case FORK_POSSIBLE:
        break;
    default:
        errno = ENOSYS;
        return -1;
    }
    __dl_fork.sp = wasi_posix_get_sp();
    size_t size = 256 * 1024 + 4 * (&__stack_high - (char *)__dl_fork.sp);
    if ((fork_buffer = malloc(size)) == NULL)
        return -1;
    __dl_fork.next = fork_buffer;
    __dl_fork.end = fork_buffer + size;
    dl_unwind();
    return 0;
}

int main(int argc, char **argv) {
    pthread_key_create(&tls_key, free_tls);
    __dl_fork.argc = argc;
    __dl_fork.argv = argv;
    return dl_start(argc, argv);
}

/* ---- functions at exit ----
 * Functions of a library run when it is closed. The list has all functions, the
 * last one is the first. */
static struct exit_function {
    struct exit_function *next;
    void (*function)(void *); /* NULL if it is not necessary any more */
    void *argument;
    int owner;
} *exit_functions;
static pthread_mutex_t exit_mutex = PTHREAD_MUTEX_INITIALIZER;

int __cxa_atexit(void (*)(void *), void *, void *);
static void run_exit_function(void *pointer) {
    struct exit_function *f = pointer;
    void (*function)(void *) = f->function;
    f->function = NULL;
    if (function)
        function(f->argument);
}
static int add_exit_function(void (*function)(void *), void *argument, int owner) {
    int result = 0;
    pthread_mutex_lock(&exit_mutex);
    /* Use one of a closed library, if the order stays the same */
    struct exit_function *f = NULL, *next = exit_functions;
    for (; next && !next->function; next = next->next)
        f = next;
    if (!f) {
        if ((f = malloc(sizeof *f)) && !__cxa_atexit(run_exit_function, f, NULL)) {
            f->next = exit_functions;
            exit_functions = f;
        } else {
            free(f);
            f = NULL;
            result = -1;
        }
    }
    if (f) {
        f->argument = argument;
        f->owner = owner;
        f->function = function;
    }
    pthread_mutex_unlock(&exit_mutex);
    return result;
}
static void run_exit_functions(int owner) {
    struct exit_function *f;
    do {
        pthread_mutex_lock(&exit_mutex);
        for (f = exit_functions; f && !(f->function && f->owner == owner);)
            f = f->next;
        pthread_mutex_unlock(&exit_mutex);
        if (f)
            run_exit_function(f);
    } while (f);
}

/* Other modules use these functions instead of the ones of wasi-libc */
int __wrap___cxa_atexit(void (*function)(void *), void *argument, void *dso) {
    return add_exit_function(function, argument, dl_owner(dso));
}
static void call(void *function) { ((void (*)(void))function)(); }
int __wrap_atexit(void (*function)(void)) {
    return add_exit_function(call, (void *)function, dl_function_owner(function));
}
int __cxa_thread_atexit(void (*)(void *), void *, void *);
int __wrap___cxa_thread_atexit(void (*function)(void *), void *object, void *dso) {
    /* A thread can need the function later */
    dl_retain(dl_owner(dso), 1);
    return __cxa_thread_atexit(function, object, dso);
}

/* The thread can get a pointer to a function from the one that had the lock */
void __dl_check(void);
int __wrap_pthread_mutex_lock(pthread_mutex_t *m) {
    int result = pthread_mutex_lock(m);
    __dl_check();
    return result;
}

static pthread_mutex_t mutex = {{{PTHREAD_MUTEX_RECURSIVE}}};
/* For fork() */
void __dl_lock(void) {
    pthread_mutex_lock(&mutex);
    pthread_mutex_lock(&exit_mutex);
}
void __dl_unlock(void) {
    pthread_mutex_unlock(&exit_mutex);
    pthread_mutex_unlock(&mutex);
}
static _Thread_local char message[256];
static _Thread_local int has_message;

char *dlerror(void) {
    if (!has_message)
        return NULL;
    has_message = 0;
    return message;
}
static void *fail(const char *name, const char *text) {
    snprintf(message, sizeof message, "%s: %s", name, text);
    has_message = 1;
    return NULL;
}

static int open_library(const char *name, char *path, size_t size) {
    if (strchr(name, '/')) {
        snprintf(path, size, "%s", name);
        return open(path, O_RDONLY | O_CLOEXEC);
    }
    const char *paths = getenv("LD_LIBRARY_PATH");
    char list[1024];
    snprintf(list, sizeof list, "%s:/lib:/usr/lib:/usr/local/lib", paths ? paths : "");
    for (char *next, *p = list; p; p = next) {
        if ((next = strchr(p, ':')))
            *next++ = 0;
        if (!*p)
            continue;
        snprintf(path, size, "%s/%s", p, name);
        int fd = open(path, O_RDONLY | O_CLOEXEC);
        if (fd >= 0)
            return fd;
    }
    errno = ENOENT;
    return -1;
}

/* Libraries have no version here: programs for Linux find libX11.so if they
 * look for libX11.so.6. This returns 0 if the name has no version. */
static int remove_version(char *name) {
    char *end = name + strlen(name), *p = end;
    while (p > name && ((p[-1] >= '0' && p[-1] <= '9') || p[-1] == '.'))
        p--;
    if (p == end || *p != '.' || p - name < 3 || memcmp(p - 3, ".so", 3))
        return 0;
    *p = 0;
    return 1;
}
static int is_c_library(const char *name) {
    static const char *const names[] = {"libc",       "libm",  "libdl",
                                        "libpthread", "librt", "libutil"};
    for (size_t i = 0; i < sizeof names / sizeof *names; i++) {
        size_t size = strlen(names[i]);
        if (!strncmp(name, names[i], size) && !strcmp(name + size, ".so"))
            return 1;
    }
    return 0;
}

static int load(const char *name) {
    const char *base = strrchr(name, '/') ? strrchr(name, '/') + 1 : name;
    int handle = dl_find(base);
    if (handle)
        return handle;

    char path[1024];
    struct stat s;
    int fd = open_library(name, path, sizeof path);
    if (fd < 0) {
        int error = errno;
        char other[1024];
        snprintf(other, sizeof other, "%s", name);
        int has_version = remove_version(other);
        char *slash = strrchr(other, '/');
        if (is_c_library(slash ? slash + 1 : other))
            return -2; /* as for dlopen(NULL) */
        if (has_version && (handle = load(other)))
            return handle;
        errno = error;
    }
    if (fd < 0 || fstat(fd, &s)) {
        fail(name, strerror(errno));
        if (fd >= 0)
            close(fd);
        return 0;
    }
    /* Other threads read it also, so it stays in memory */
    char *data = malloc(s.st_size + 1);
    size_t size = 0;
    for (ssize_t n; data && (n = read(fd, data + size, s.st_size - size)) > 0;)
        size += n;
    close(fd);
    if (!data)
        return fail(name, strerror(errno)), 0;

    while ((handle = dl_open(data, size, base)) == -1) {
        char needed[256];
        dl_message(needed, sizeof needed);
        if (!load(needed)) {
            free(data);
            return 0;
        }
    }
    if (!handle) {
        char text[200];
        dl_message(text, sizeof text);
        fail(name, text);
        free(data);
    }
    return handle;
}

static void close_unused(void) {
    /* A destructor can call dlclose() */
    static int is_closing;
    if (is_closing)
        return;
    is_closing = 1;
    for (int handle; (handle = dl_unused());) {
        run_exit_functions(handle);
        /* The destructor of this library can also call dlopen() for it */
        if (dl_unused() == handle)
            dl_close(handle);
    }
    is_closing = 0;
}

void *dlopen(const char *name, int flags) {
    if (!name)
        return (void *)-2; /* like RTLD_DEFAULT, but not an error */
    pthread_mutex_lock(&mutex);
    int handle;
    if (flags & RTLD_NOLOAD) {
        const char *slash = strrchr(name, '/');
        char other[1024];
        snprintf(other, sizeof other, "%s", slash ? slash + 1 : name);
        if (!(handle = dl_find(other)) &&
            !(remove_version(other) && (handle = dl_find(other))))
            fail(name, "not loaded");
    } else
        handle = load(name);
    if (handle)
        dl_retain(handle, !!(flags & RTLD_NODELETE));
    else
        close_unused(); /* libraries that it needs */
    pthread_mutex_unlock(&mutex);
    return (void *)(intptr_t)handle;
}
void *dlsym(void *restrict handle, const char *restrict name) {
    int is_found = 0;
    void *address = dl_symbol((intptr_t)handle, name, &is_found);
    return is_found ? address : fail(name, "symbol not found");
}
int dlclose(void *pointer) {
    int handle = (intptr_t)pointer;
    if (handle < 0)
        return 0; /* the program */
    pthread_mutex_lock(&mutex);
    int is_valid = dl_release(handle);
    if (is_valid)
        close_unused();
    else
        fail("dlclose", "wrong handle");
    pthread_mutex_unlock(&mutex);
    return is_valid ? 0 : -1;
}
