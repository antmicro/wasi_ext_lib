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
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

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

int main(int argc, char **argv) { return dl_start(argc, argv); }

/* Libraries that were opened later, see src/dynamic-linker.ts of jswasi: number
 * of them, and addresses of the first and the last one. Other threads check the
 * number. */
int __dl_events[3];
/* Memory with thread-local variables of each library */
static _Thread_local void *tls[256];
void **__dl_tls(void) { return tls; }

static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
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

static int load(const char *name) {
    const char *base = strrchr(name, '/') ? strrchr(name, '/') + 1 : name;
    int handle = dl_find(base);
    if (handle)
        return handle;

    char path[1024];
    struct stat s;
    int fd = open_library(name, path, sizeof path);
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

void *dlopen(const char *name, int flags) {
    if (!name)
        return (void *)-2; /* like RTLD_DEFAULT, but not an error */
    pthread_mutex_lock(&mutex);
    int handle = load(name);
    pthread_mutex_unlock(&mutex);
    return (void *)(intptr_t)handle;
}
void *dlsym(void *restrict handle, const char *restrict name) {
    int is_found = 0;
    void *address = dl_symbol((intptr_t)handle, name, &is_found);
    return is_found ? address : fail(name, "symbol not found");
}
/* Libraries stay in memory */
int dlclose(void *handle) { return 0; }
