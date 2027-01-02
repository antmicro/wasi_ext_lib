/*
 * Copyright (c) 2026 Antmicro <www.antmicro.com>
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * POSIX functions that wasi-libc does not have, for programs that run on
 * jswasi. See README.md.
 *
 * vfork(): the "child" runs in the parent. All changes that it makes to the
 * descriptor table, the working directory and the signal handlers are recorded.
 * exec*() spawns the program in the background, restores the state and jumps
 * back to vfork(), which then returns the pid.
 */
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <limits.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <linux/kd.h>
#include <linux/vt.h>
#include <mntent.h>
#include <net/if.h>
#include <netdb.h>
#include <poll.h>
#include <pty.h>
#include <pwd.h>
#include <setjmp.h>
#include <signal.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/resource.h>
#include <sys/select.h>
#include <sys/shm.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/statvfs.h>
#include <sys/sysinfo.h>
#include <sys/time.h>
#include <sys/uio.h>
#include <sys/un.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#include <utmp.h>
#include <wasi/api.h>
#include <wasi_ext_lib.h>

extern int __real_open(const char *, int, ...);
extern int __real_gethostname(char *, size_t);
extern int __real_close(int);
extern int __real_chdir(const char *);
extern int __real_fcntl(int, int, ...);
extern _Noreturn void __real__exit(int);
int __syscall(const char *, char *, uint8_t *, size_t);

/* Programs with threads: a thread holds the lock also in the "child" of
 * vfork(), because that changes the descriptors of the process */
#ifdef _REENTRANT
#include <pthread.h>
static pthread_mutex_t mutex;
__attribute__((constructor(101))) static void init_mutex(void) {
    pthread_mutexattr_t a;
    pthread_mutexattr_init(&a);
    pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&mutex, &a);
}
#define LOCK() pthread_mutex_lock(&mutex)
#define UNLOCK() pthread_mutex_unlock(&mutex)
#else
#define LOCK() (void)0
#define UNLOCK() (void)0
#endif

static int fail(int e) {
    errno = e;
    return -1;
}

/* ---- raw descriptor operations ---- */
#define SAVE_FD_MIN 100
#define MAX_FD 1023
static int fd_open(int fd) {
    __wasi_fdstat_t s;
    return fd >= 0 && __wasi_fd_fdstat_get(fd, &s) == 0;
}
static int get_cloexec(int fd) {
    return (wasi_ext_fcntl(fd, WASI_EXT_F_GETFD, NULL) &
            WASI_EXT_FDFLAG_CLOEXEC) != 0;
}
static void set_cloexec(int fd, int on) {
    __wasi_fdflags_t f = on ? WASI_EXT_FDFLAG_CLOEXEC : 0;
    wasi_ext_fcntl(fd, WASI_EXT_F_SETFD, &f);
}
static int free_fd(int min) {
    for (; min < MAX_FD; min++)
        if (!fd_open(min))
            return min;
    return -1;
}

/* WASI passes the root directory as fd 3, but shell scripts use fd 3 for their
 * own files. Keep the root directory at ROOT_FD also, and let libc use that
 * one. */
#define ROOT_FD 1023
int __wasilibc_register_preopened_fd(int, const char *);
__attribute__((constructor(101))) static void move_root(void) {
    if (!fd_open(ROOT_FD) && __wasi_fd_renumber(3, ROOT_FD))
        return;
    __wasilibc_register_preopened_fd(ROOT_FD, "/");
}

/* ---- vfork ---- */
struct saved_fd {
    int fd, copy, cloexec;
    int is_closed; /* the descriptor is still open for other threads */
};
struct frame {
    jmp_buf jb;
    int pid, n;
    struct saved_fd *fds;
    char *cwd;
    struct sigaction sig[_NSIG];
    int pgid;    /* setpgid() of the "child": -1 not called, 0 own group */
    int session; /* the "child" called setsid() */
    int tty;     /* tcsetpgrp() of the "child": descriptor or -1 */
};
static _Thread_local struct frame frames[4];
static _Thread_local int depth, last_pid;
static struct sigaction handlers[_NSIG];
static void signals_init(void);
static unsigned handler_mask(int ignored);
static int interrupted(void);

/* children that this process already knows to be dead */
struct child {
    struct child *next;
    int pid, status;
};
static struct child *children;
static sigset_t blocked, pending;
static void signals_init(void);
static void add_child(int pid, int status) {
    struct child *c = malloc(sizeof *c);
    LOCK();
    *c = (struct child){children, pid, status};
    children = c;
    UNLOCK();
}

jmp_buf *wasi_posix_vfork_enter(void) {
    if (depth == 4)
        abort();
    LOCK();
    signals_init();
    struct frame *f = &frames[depth++];
    f->n = 0;
    f->fds = NULL;
    f->cwd = NULL;
    f->pgid = f->tty = -1;
    f->session = 0;
    memcpy(f->sig, handlers, sizeof handlers);
    return &f->jb;
}
pid_t wasi_posix_vfork_pid(void) { return last_pid; }

/* fd is a copy that vfork() keeps for the parent */
static int is_copy(int fd) {
    for (int d = 0; d < depth; d++)
        for (int i = 0; i < frames[d].n; i++)
            if (fd >= 0 && frames[d].fds[i].copy == fd)
                return 1;
    return 0;
}
static struct saved_fd *find_saved(int fd) {
    struct frame *f = &frames[depth - 1];
    for (int i = 0; i < f->n; i++)
        if (f->fds[i].fd == fd)
            return &f->fds[i];
    return NULL;
}
static struct saved_fd *add_saved(int fd) {
    struct frame *f = &frames[depth - 1];
    f->fds = realloc(f->fds, (f->n + 1) * sizeof *f->fds);
    f->fds[f->n] = (struct saved_fd){fd, -1, 0, 0};
    return &f->fds[f->n++];
}
/* call before the "child" changes fd */
static void save_fd(int fd) {
    if (!depth || fd < 0)
        return;
    struct saved_fd *s = find_saved(fd);
    if (s && !s->is_closed)
        return;
    if (!s)
        s = add_saved(fd);
    if (fd_open(fd)) {
        if (!s->is_closed)
            s->cloexec = get_cloexec(fd);
        s->copy = free_fd(SAVE_FD_MIN);
        __wasi_fd_renumber(fd, s->copy);
        set_cloexec(s->copy, 1);
    }
    s->is_closed = 0;
}
/* Programs close all descriptors before exec(), but other threads use them at
 * the same time. So they stay open, and the new program does not get them.
 * Returns 0 if that is not possible. */
static int close_for_program(int fd) {
    if (!depth || fd < 3 || !fd_open(fd) || find_saved(fd))
        return 0;
    struct saved_fd *s = add_saved(fd);
    s->cloexec = get_cloexec(fd);
    s->is_closed = 1;
    set_cloexec(fd, 1);
    return 1;
}
/* call after the "child" got a new fd */
static int new_fd(int fd) {
    if (depth && fd >= 0 && !find_saved(fd))
        add_saved(fd);
    return fd;
}

static _Noreturn void leave(int pid) {
    struct frame *f = &frames[--depth];
    for (int i = f->n - 1; i >= 0; i--) {
        struct saved_fd *s = &f->fds[i];
        if (s->is_closed)
            set_cloexec(s->fd, s->cloexec);
        else if (s->copy >= 0) {
            __wasi_fd_renumber(s->copy, s->fd);
            set_cloexec(s->fd, s->cloexec);
            __real_close(s->copy);
        } else if (fd_open(s->fd))
            __real_close(s->fd);
    }
    free(f->fds);
    if (f->cwd) {
        __real_chdir(f->cwd);
        wasi_ext_chdir(f->cwd);
        free(f->cwd);
    }
    memcpy(handlers, f->sig, sizeof handlers);
    last_pid = pid;
    UNLOCK();
    longjmp(f->jb, 1);
}

static int fake_pid =
    100000; /* a "child" that did not exec has no kernel pid */
_Noreturn void __wrap__exit(int code) {
    if (depth) {
        add_child(++fake_pid, (code & 0xff) << 8);
        leave(fake_pid);
    }
    __real__exit(code);
}

enum { HANDLED = 1, NO_RESTART = 2 }; /* results of interrupted() */
static int syscall_ints(const char *name, int *out, size_t size,
                        const char *fmt, ...) {
    char args[64];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(args, sizeof args, fmt, ap);
    va_end(ap);
    return __syscall(name, args, (uint8_t *)out, size);
}
static pid_t kernel_wait(pid_t pid, int *status, int opt) {
    int r[4] = {0}; /* pid, exit code, signal, 1 if stopped or 2 if continued */
    int e = syscall_ints("waitpid", r, sizeof r, "{\"pid\":%d,\"options\":%d}",
                         pid, opt & (WNOHANG | WUNTRACED | WCONTINUED));
    if (e)
        return fail(e);
    *status = r[3] == 2   ? 0xffff
              : r[3] == 1 ? r[2] << 8 | 0x7f
              : r[2]      ? r[2]
                          : (r[1] & 0xff) << 8;
    return r[0];
}
pid_t waitpid(pid_t pid, int *status, int opt) {
    int st = 0;
    LOCK();
    for (struct child **p = &children, *c; (c = *p); p = &c->next)
        if (pid <= 0 || c->pid == pid) {
            int r = c->pid;
            if (status)
                *status = c->status;
            *p = c->next;
            UNLOCK();
            free(c);
            return r;
        }
    UNLOCK();
    pid_t r;
    while ((r = kernel_wait(pid, &st, opt)) < 0 && errno == EINTR)
        if (interrupted() & NO_RESTART)
            return fail(EINTR);
    if (r > 0 && status)
        *status = st;
    return r;
}
pid_t wait(int *s) { return waitpid(-1, s, 0); }

/* init has PID 0 in jswasi, but 0 is not a valid process group in POSIX: show
 * another number */
#define INIT_PGRP 0x7ffffffe
static pid_t pgrp_out(pid_t g) { return g ? g : INIT_PGRP; }
static pid_t pgrp_in(pid_t g) { return g == INIT_PGRP ? 0 : g; }
static int setpgid_kernel(pid_t pid, pid_t pgid) {
    return syscall_ints("setpgid", NULL, 0, "{\"pid\":%d,\"pgid\":%d}", pid,
                        pgid);
}
#define TIOCGPGRP_EXT                                                          \
    _IOR(0x54, 0x0f, 4) /* with the size, as jswasi needs it */
#define TIOCSPGRP_EXT _IOW(0x54, 0x10, 4)
static int set_foreground(int fd, int pgid) {
    pgid = pgrp_in(pgid);
    return wasi_ext_ioctl(fd, TIOCSPGRP_EXT, &pgid);
}

/* a script without "#!" or a binary for another system */
static int is_executable(const char *path) {
    unsigned char m[4] = {0};
    int fd = __real_open(path, O_RDONLY);
    if (fd < 0)
        return 0;
    read(fd, m, 4);
    __real_close(fd);
    return !memcmp(m, "\0asm", 4) || !memcmp(m, "#!", 2);
}

/* Length of the UTF-8 character at `s`, 0 if it is not valid */
static int utf8_length(const unsigned char *s) {
    int n = *s < 0x80 ? 1 : *s < 0xc2 ? 0 : *s < 0xe0 ? 2 : *s < 0xf0 ? 3 : 4;
    if (*s > 0xf4)
        return 0;
    for (int i = 1; i < n; i++)
        if ((s[i] & 0xc0) != 0x80)
            return 0;
    /* too long, a surrogate or above U+10FFFF */
    if ((*s == 0xe0 && s[1] < 0xa0) || (*s == 0xed && s[1] > 0x9f) ||
        (*s == 0xf0 && s[1] < 0x90) || (*s == 0xf4 && s[1] > 0x8f))
        return 0;
    return n;
}

/* Write a JSON string. The request must be valid UTF-8, so other bytes are
 * lone surrogates from U+DC80 to U+DCFF, which the kernel changes back. */
static void put_string(FILE *f, const char *text, size_t length) {
    const unsigned char *s = (const unsigned char *)text, *end = s + length;
    fputc('"', f);
    while (s < end) {
        int n = utf8_length(s);
        if (n == 0)
            fprintf(f, "\\udc%02x", *s);
        else if (*s < ' ' || *s == '"' || *s == '\\')
            fprintf(f, "\\u%04x", *s);
        else
            fwrite(s, 1, n, f);
        s += n ? n : 1;
    }
    fputc('"', f);
}
static void put_member(FILE *f, const char *name, const char *text) {
    fprintf(f, ",\"%s\":", name);
    put_string(f, text, strlen(text));
}

/* wasi_ext_spawn() has no parameters for argv[0] and for the complete
 * environment */
static int spawn_program(const char *path, char *const argv[],
                         char *const envp[], int background, int *pid) {
    struct frame *f = background ? &frames[depth - 1] : NULL;
    char *request = NULL;
    size_t size;
    FILE *r = open_memstream(&request, &size);
    if (!r)
        return -ENOMEM;

    /* Programs without this library find the root directory only at fd 3. It
     * must not change in this process, because other threads can use it. */
    struct Redirect root = {{.fd_src = ROOT_FD}, 3, DUPLICATE};
    int needs_root = (!fd_open(3) || get_cloexec(3)) && fd_open(ROOT_FD);
    fprintf(r,
            "{\"clear_env\":true,\"background\":%s,\"exec\":%s,"
            "\"ignored_signals\":%u,\"redirects_ptr\":%lu,\"n_redirects\":%d",
            background ? "true" : "false", background ? "false" : "true",
            handler_mask(1), (unsigned long)&root, needs_root);
    if (f && f->pgid >= 0) /* the program must not start in a wrong group */
        fprintf(r, ",\"pgid\":%d,\"session\":%s,\"foreground\":%s",
                pgrp_in(f->pgid), f->session ? "true" : "false",
                f->tty >= 0 ? "true" : "false");
    put_member(r, "path", path);
    if (argv[0])
        put_member(r, "argv0", argv[0]);
    fputs(",\"args\":[", r);
    for (int i = 1; argv[0] && argv[i]; i++) {
        if (i > 1)
            fputc(',', r);
        put_string(r, argv[i], strlen(argv[i]));
    }
    fputs("],\"extended_env\":{", r);
    for (const char *separator = ""; envp && *envp; envp++) {
        const char *eq = strchr(*envp, '=');
        if (!eq)
            continue;
        fputs(separator, r);
        put_string(r, *envp, eq - *envp);
        fputc(':', r);
        put_string(r, eq + 1, strlen(eq + 1));
        separator = ",";
    }
    fputs("}}", r);
    if (fclose(r)) {
        free(request);
        return -ENOMEM;
    }

    int out[2] = {0, -1}; /* error, pid */
    int rc = __syscall("spawn", request, (uint8_t *)out, sizeof out);
    free(request);
    *pid = out[1];
    return out[0] ? -out[0] : rc;
}

int execve(const char *path, char *const argv[], char *const envp[]) {
    struct stat st;
    char abs[PATH_MAX];
    if (stat(path, &st))
        return -1;
    if (S_ISDIR(st.st_mode))
        return fail(EACCES);
    if (path[0] != '/') {
        if (!getcwd(abs, sizeof abs) ||
            strlen(abs) + strlen(path) + 2 > sizeof abs)
            return fail(ENAMETOOLONG);
        strcat(strcat(abs, "/"), path);
        path = abs;
    }
    if (!is_executable(path))
        return fail(ENOEXEC);
    fflush(NULL);
    int pid = -1;
    /* exec without vfork: the kernel ends this process together with the new
     * one */
    signals_init();
    int rc = spawn_program(path, argv, envp, depth > 0, &pid);
    if (!depth)
        __real__exit(rc < 0 ? 126 : rc);
    if (pid <= 0)
        return fail(EAGAIN);
    leave(pid);
}
int execv(const char *p, char *const a[]) { return execve(p, a, environ); }
int execvpe(const char *file, char *const argv[], char *const envp[]) {
    if (strchr(file, '/'))
        return execve(file, argv, envp);
    const char *p = getenv("PATH");
    if (!p)
        p = "/usr/bin:/bin";
    char buf[PATH_MAX];
    for (;; p++) {
        size_t l = strcspn(p, ":");
        struct stat st;
        snprintf(buf, sizeof buf, "%.*s%s%s", (int)l, p, l ? "/" : "", file);
        if (!stat(buf, &st) && !S_ISDIR(st.st_mode))
            return execve(buf, argv, envp);
        p += l;
        if (!*p)
            return fail(ENOENT);
    }
}
int execvp(const char *f, char *const a[]) { return execvpe(f, a, environ); }
#define VA_ARGV(first)                                                         \
    va_list ap;                                                                \
    int n = 1;                                                                 \
    va_start(ap, first);                                                       \
    while (va_arg(ap, char *))                                                 \
        n++;                                                                   \
    va_end(ap);                                                                \
    char *argv[n + 1];                                                         \
    argv[0] = (char *)first;                                                   \
    va_start(ap, first);                                                       \
    for (int i = 1; i <= n; i++)                                               \
        argv[i] = va_arg(ap, char *);                                          \
    va_end(ap)
int execl(const char *p, const char *a, ...) {
    VA_ARGV(a);
    return execv(p, argv);
}
int execlp(const char *p, const char *a, ...) {
    VA_ARGV(a);
    return execvp(p, argv);
}
static int my_pid = -1;

/* ---- fork ----
 * The child has a copy of the memory, but its WebAssembly stack is empty, so it
 * can not return from this function. It calls child(arg) instead, and exits
 * when that function returns. Data on the stack of the parent is in the memory,
 * so pointers to it are valid in the child. */
#ifdef _REENTRANT
#define TLS_BASE __builtin_wasm_tls_base()
#define SET_TLS_BASE                                                           \
    "local.get 1\n"                                                            \
    "i32.load 8\n"                                                             \
    "global.set __tls_base\n"
__asm__(".globaltype __tls_base, i32\n");
#else
#define TLS_BASE NULL
#define SET_TLS_BASE
#endif
struct fork_state {
    _Alignas(16) void (*child)(void *);
    void *arg;
    void *tls; /* data of the thread that calls fork() */
};

/* The kernel copies the memory while other threads run. The copy of the heap is
 * only good if no thread changes it at this time. */
#ifdef _REENTRANT
static int allocating; /* number of threads in functions of the heap */
static void *copying;  /* TLS_BASE of the thread that waits for the copy */
static void enter_heap(void) {
    for (;;) {
        __atomic_add_fetch(&allocating, 1, __ATOMIC_SEQ_CST);
        void *thread = __atomic_load_n(&copying, __ATOMIC_SEQ_CST);
        if (thread == NULL || thread == TLS_BASE)
            return;
        __atomic_sub_fetch(&allocating, 1, __ATOMIC_SEQ_CST);
        LOCK();
        UNLOCK();
    }
}
static void leave_heap(void) {
    __atomic_sub_fetch(&allocating, 1, __ATOMIC_SEQ_CST);
}
static void start_copy(void) {
    __atomic_store_n(&copying, TLS_BASE, __ATOMIC_SEQ_CST);
    while (__atomic_load_n(&allocating, __ATOMIC_SEQ_CST))
        __wasi_sched_yield();
}
static void end_copy(void) {
    __atomic_store_n(&copying, NULL, __ATOMIC_SEQ_CST);
}

#define HEAP_FUNCTION(type, name, parameters, arguments)                       \
    type __real_##name parameters;                                             \
    type __wrap_##name parameters {                                            \
        enter_heap();                                                          \
        type result = __real_##name arguments;                                 \
        leave_heap();                                                          \
        return result;                                                         \
    }
HEAP_FUNCTION(void *, malloc, (size_t size), (size))
HEAP_FUNCTION(void *, calloc, (size_t count, size_t size), (count, size))
HEAP_FUNCTION(void *, realloc, (void *p, size_t size), (p, size))
HEAP_FUNCTION(void *, aligned_alloc, (size_t align, size_t size), (align, size))
HEAP_FUNCTION(int, posix_memalign, (void **p, size_t align, size_t size),
              (p, align, size))
void __real_free(void *);
void __wrap_free(void *p) {
    enter_heap();
    __real_free(p);
    leave_heap();
}
#else
#define start_copy() (void)0
#define end_copy() (void)0
#endif

#ifdef WASI_POSIX_DYNAMIC
/* See dl.c: no other thread is in dlopen() or dlclose() during the copy,
 * because the child could not use them */
void __dl_lock(void);
void __dl_unlock(void);
#else
#define __dl_lock() (void)0
#define __dl_unlock() (void)0
#endif

pid_t wasi_posix_fork(void (*child)(void *), void *arg) {
    struct fork_state s = {child, arg, TLS_BASE};
    int pid;
    if (depth)
        return fail(ENOSYS); /* not in the "child" of vfork() */
    signals_init();
    __dl_lock();
    LOCK();
    start_copy();
    int e = syscall_ints("fork", &pid, sizeof pid, "{\"arg\":%d}",
                         (int)(intptr_t)&s);
    end_copy();
    UNLOCK();
    __dl_unlock();
    return e ? fail(e) : pid;
}
/* fork.c replaces the weak functions */
__attribute__((weak)) void wasi_posix_call_child(void (*child)(void *),
                                                 void *arg) {
    child(arg);
}
__attribute__((used)) static void fork_child(int pid, struct fork_state *s) {
    my_pid = pid;
    children = NULL;
    pending = 0;
    end_copy();
    UNLOCK();
    __dl_unlock();
    wasi_posix_call_child(s->child, s->arg);
    exit(0);
}
/* The kernel starts the child here. The stack continues below the state in the
 * frame of wasi_posix_fork(). */
__asm__(".globaltype __stack_pointer, i32\n"
        ".functype fork_child (i32, i32) -> ()\n"
        ".globl wasi_fork_start\n"
        ".type wasi_fork_start,@function\n"
        ".export_name wasi_fork_start, wasi_fork_start\n"
        "wasi_fork_start:\n"
        ".functype wasi_fork_start (i32, i32) -> ()\n"
        "local.get 1\n"
        "global.set __stack_pointer\n" SET_TLS_BASE "local.get 0\n"
        "local.get 1\n"
        "call fork_child\n"
        "end_function\n");
__attribute__((weak)) pid_t fork(void) { return fail(ENOSYS); }

/* ---- locks ---- */
#ifdef WASI_POSIX_DYNAMIC
/* Load libraries that a different thread has opened and remove those that it
 * has closed, before this thread can call a function in them, see dl.c */
extern int __dl_state[4];
void __dl_check(void) {
    static _Thread_local int libraries;
    if (__atomic_load_n(&__dl_state[0], __ATOMIC_ACQUIRE) != libraries) {
        libraries = __dl_state[0];
        __wasi_sched_yield();
    }
}
#else
#define __dl_check() (void)0
#endif

#ifdef _REENTRANT
/* The kernel does not see that a thread waits for a lock, and would count the
 * time as CPU time. Other kernels ignore these requests. They must not use
 * malloc(), because it also has a lock. */
#define REQUEST(name)                                                          \
    "!{\"command\":\"" name "\",\"buf_len\":0,\"buf_ptr\":\"0x0\"}"
static void set_waiting(int is_waiting) {
    uint8_t out;
    size_t n;
    (void)!__wasi_path_readlink(
        3, is_waiting ? REQUEST("thread_wait") : REQUEST("thread_continue"),
        &out, 0, &n);
}
int __real___wasilibc_futex_wait(volatile void *, int, int, int64_t);
int __wrap___wasilibc_futex_wait(volatile void *p, int op, int value,
                                 int64_t timeout) {
    if (__atomic_load_n((volatile int *)p, __ATOMIC_SEQ_CST) != value) {
        __dl_check();
        return __real___wasilibc_futex_wait(p, op, value, timeout);
    }
    set_waiting(1);
    int r = __real___wasilibc_futex_wait(p, op, value, timeout);
    set_waiting(0);
    return r;
}
void __real___wait(volatile int *, volatile int *, int, int);
void __wrap___wait(volatile int *p, volatile int *waiters, int value,
                   int priv) {
    /* Most locks are free again after a short time */
    for (int i = 0; i < 100; i++)
        if (__atomic_load_n(p, __ATOMIC_SEQ_CST) != value) {
            __dl_check();
            return;
        }
    set_waiting(1);
    __real___wait(p, waiters, value, priv);
    set_waiting(0);
}
#endif

/* ---- descriptors ---- */
__wasi_errno_t __real___wasi_path_open(__wasi_fd_t, __wasi_lookupflags_t,
                                       const char *, __wasi_oflags_t,
                                       __wasi_rights_t, __wasi_rights_t,
                                       __wasi_fdflags_t, __wasi_fd_t *);
/* fopen() also calls it */
__wasi_errno_t
__wrap___wasi_path_open(__wasi_fd_t dir, __wasi_lookupflags_t lookup,
                        const char *path, __wasi_oflags_t flags,
                        __wasi_rights_t rights, __wasi_rights_t inheriting,
                        __wasi_fdflags_t fd_flags, __wasi_fd_t *fd) {
    /* This file of the kernel has a different format than in Linux */
    static const char name[] = "/mountinfo";
    const char *root = path + (path[0] == '/');
    size_t size = strlen(root), name_size = sizeof name - 1;
    if (size > 5 + name_size && size < 64 && !memcmp(root, "proc/", 5) &&
        !strcmp(root + size - name_size, name)) {
        char linux_path[80];
        snprintf(linux_path, sizeof linux_path, "%.*s/linux_mountinfo",
                 (int)(size - name_size), root);
        if (!__real___wasi_path_open(ROOT_FD, lookup, linux_path, flags, rights,
                                     inheriting, fd_flags, fd))
            return 0;
    }
    return __real___wasi_path_open(dir, lookup, path, flags, rights, inheriting,
                                   fd_flags, fd);
}
static int is_session_leader; /* since setsid() */
int __wrap_open(const char *path, int flags, ...) {
    /* Old programs use the numbers 0, 1 and 2, these constants are different in
     * wasi-libc */
    static const int modes[] = {O_RDONLY, O_WRONLY, O_RDWR};
    if (!(flags & O_ACCMODE) && (flags & 3) < 3)
        flags = (flags & ~3) | modes[flags & 3];
    int fd = __real_open(path, flags & ~O_NOCTTY, 0666);
    /* POSIX: the lowest free number. The shell needs it after close(0), the
     * kernel takes any. */
    int low = depth && fd > 0 ? free_fd(0) : -1;
    if (low >= 0 && low < fd) {
        int cloexec = get_cloexec(fd);
        __wasi_fd_renumber(fd, low);
        __real_close(fd);
        if (cloexec)
            set_cloexec(low, 1);
        fd = low;
    }
    fd = new_fd(fd);
    /* Like in Linux, the first terminal that a session leader opens becomes the
     * terminal of the session */
    if (fd >= 0 && !(flags & O_NOCTTY) &&
        (depth ? frames[depth - 1].session && frames[depth - 1].tty < 0
               : is_session_leader)) {
        int error = errno;
        if (wasi_ext_isatty(fd) == 1 && !ioctl(fd, TIOCSCTTY, NULL))
            is_session_leader = 0;
        errno = error;
    }
    return fd;
}
int __wrap_close(int fd) {
    if (fd == ROOT_FD || is_copy(fd)) /* programs close all before exec() */
        return fail(EBADF);
    if (close_for_program(fd))
        return 0;
    if (depth && find_saved(fd) && find_saved(fd)->is_closed)
        return fail(EBADF);
    save_fd(fd);
    return __real_close(fd);
}
int dup2(int from, int to) {
    if (!fd_open(from))
        return fail(EBADF);
    if (from == to)
        return to;
    save_fd(to);
    int e = __wasi_fd_renumber(from, to); /* dup2 semantics in jswasi */
    return e ? fail(e) : to;
}
static int dup_min(int fd, int min, int cloexec) {
    if (!fd_open(fd))
        return fail(EBADF);
    LOCK(); /* two threads must not get the same descriptor */
    int to = free_fd(min);
    int e = to < 0 ? EMFILE : __wasi_fd_renumber(fd, to);
    UNLOCK();
    if (e)
        return fail(e);
    if (cloexec)
        set_cloexec(to, 1);
    return new_fd(to);
}
int dup(int fd) { return dup_min(fd, 0, 0); }
int __wrap_fcntl(int fd, int cmd, ...) {
    va_list ap;
    va_start(ap, cmd);
    int arg = va_arg(ap, int);
    va_end(ap);
    switch (cmd) {
    case F_DUPFD:
        return dup_min(fd, arg, 0);
    case F_DUPFD_CLOEXEC:
        return dup_min(fd, arg, 1);
    case F_GETFD:
        return fd_open(fd) ? get_cloexec(fd) : fail(EBADF);
    case F_SETFD:
        if (!fd_open(fd))
            return fail(EBADF);
        set_cloexec(fd, arg & 1);
        return 0;
    }
    return __real_fcntl(fd, cmd, arg);
}
/* FIFO mode with a size limit and EPIPE, as for a POSIX pipe */
#define FIFOSPIPE _IOW(0, 3, 4)
int pipe(int p[2]) {
    static int n;
    char path[64];
    int one = 1, e;
    snprintf(path, sizeof path, "/dev/pipe-%d-%d", getpid(),
             __atomic_fetch_add(&n, 1, __ATOMIC_RELAXED));
    if ((e = wasi_ext_mknod(path, -1)))
        return fail(e);
    p[0] = __wrap_open(path, O_RDONLY);
    p[1] = __wrap_open(path, O_WRONLY);
    if (p[0] < 0 || p[1] < 0)
        return -1;
    wasi_ext_ioctl(p[0], FIFOSCLOSERM, &one);
    wasi_ext_ioctl(p[0], FIFOSPIPE, &one);
    return 0;
}
int __wrap_isatty(int fd) {
    if (!fd_open(fd)) {
        errno = EBADF;
        return 0;
    }
    if (wasi_ext_isatty(fd) == 1)
        return 1;
    errno = ENOTTY;
    return 0;
}
/* wasi-libc does not see a terminal if the descriptor has the rights to seek */
__attribute__((constructor)) static void set_buffers(void) {
    static char buf[16384];
    if (__wrap_isatty(1))
        setvbuf(stdout, NULL, _IOLBF, 0);
    else
        setvbuf(stdout, buf, _IOFBF,
                sizeof buf); /* 1 KB in wasi-libc: too many system calls */
}
/* Reads, writes and waits, also from stdio and sleep(), use these functions.
 * The kernel returns EINTR if there is a signal with a handler. */
#define WASI_WRAP(name, params, args, stop)                                    \
    __wasi_errno_t __real___wasi_##name params;                                \
    static __wasi_errno_t restart_##name params {                              \
        for (;;) {                                                             \
            __wasi_errno_t e = __real___wasi_##name args;                      \
            if (e != __WASI_ERRNO_INTR || (interrupted() & (stop)))            \
                return e;                                                      \
        }                                                                      \
    }
WASI_WRAP(fd_read,
          (__wasi_fd_t fd, const __wasi_iovec_t *v, size_t n,
           __wasi_size_t *done),
          (fd, v, n, done), NO_RESTART)
WASI_WRAP(fd_write,
          (__wasi_fd_t fd, const __wasi_ciovec_t *v, size_t n,
           __wasi_size_t *done),
          (fd, v, n, done), NO_RESTART)
WASI_WRAP(poll_oneoff,
          (const __wasi_subscription_t *in, __wasi_event_t *out,
           __wasi_size_t n, __wasi_size_t *done),
          (in, out, n, done), HANDLED)
__wasi_errno_t __wrap___wasi_fd_read(__wasi_fd_t fd, const __wasi_iovec_t *v,
                                     size_t n, __wasi_size_t *done) {
    return restart_fd_read(fd, v, n, done);
}
__wasi_errno_t __wrap___wasi_poll_oneoff(const __wasi_subscription_t *in,
                                         __wasi_event_t *out, __wasi_size_t n,
                                         __wasi_size_t *done) {
    return restart_poll_oneoff(in, out, n, done);
}
__wasi_errno_t __wrap___wasi_fd_write(__wasi_fd_t fd, const __wasi_ciovec_t *v,
                                      size_t n, __wasi_size_t *done) {
    __wasi_errno_t e = restart_fd_write(fd, v, n, done);
    if (e == __WASI_ERRNO_PIPE)
        raise(SIGPIPE); /* stops the program if it has no handler */
    return e;
}
int __wrap_chdir(const char *p) {
    char *old = depth && !frames[depth - 1].cwd ? getcwd(NULL, 0) : NULL;
    if (__real_chdir(p)) {
        free(old);
        return -1;
    }
    if (old)
        frames[depth - 1].cwd = old;
    char now[PATH_MAX];
    if (getcwd(now, sizeof now))
        wasi_ext_chdir(now);
    return 0;
}
int fchdir(int fd) { return fail(ENOSYS); }

/* wasi has no permission bits: show rwxr-xr-x. It also has no type for named
 * pipes, the kernel describes them as unknown files. */
static void set_mode(struct stat *st) {
    if ((st->st_mode & S_IFMT) == 0)
        st->st_mode |= S_IFIFO;
    st->st_mode |= 0755;
}
#define STAT_WRAP(name)                                                        \
    extern int __real_##name(const char *, struct stat *);                     \
    int __wrap_##name(const char *path, struct stat *st) {                     \
        int r = __real_##name(path, st);                                       \
        if (!r)                                                                \
            set_mode(st);                                                      \
        return r;                                                              \
    }
STAT_WRAP(stat)
STAT_WRAP(lstat)
extern int __real_fstat(int fd, struct stat *st);
int __wrap_fstat(int fd, struct stat *st) {
    __wasi_fdstat_t f;
    if (__real_fstat(fd, st))
        return -1;
    /* the kernel describes pipes as regular files here, but not in fdstat */
    if (S_ISREG(st->st_mode) && __wasi_fd_fdstat_get(fd, &f) == 0 &&
        f.fs_filetype == __WASI_FILETYPE_CHARACTER_DEVICE)
        st->st_mode &= ~S_IFMT;
    set_mode(st);
    return 0;
}

/* ---- terminal ---- */
static int tty_check(int fd) {
    return __wrap_isatty(fd) ? 0 : -1;
} /* ioctl on a closed fd hangs the kernel */
static int neg(int e) { return e ? fail(abs(e)) : 0; }
int tcgetattr(int fd, struct termios *t) {
    return tty_check(fd) ? -1 : neg(wasi_ext_tcgetattr(fd, t));
}
int tcsetattr(int fd, int a, const struct termios *t) {
    return tty_check(fd) ? -1 : neg(wasi_ext_tcsetattr(fd, a, t));
}
/* ---- framebuffer, input devices and the console ----
 * The numbers of requests in Linux do not have the direction and the size of
 * the data, but the kernel needs them. */
#define REQUEST(request, direction, type)                                      \
    ((unsigned)direction(((request) >> 8 & 0xff), ((request) & 0xff),          \
                         sizeof(type)))
#define _IOWR_POSIX(maj, func, size) _IOC(3U, maj, func, size)
/* The argument is a number, not a pointer */
static int value_ioctl(int fd, unsigned req, void *arg) {
    int value = (int)(intptr_t)arg;
    return neg(wasi_ext_ioctl(fd, REQUEST(req, _IOW, int), &value));
}
static int is_device(int fd) {
    struct stat st;
    return !fstat(fd, &st) && S_ISCHR(st.st_mode) && !__wrap_isatty(fd);
}

/* A mapping of /dev/fb0 is an ordinary buffer. The kernel copies its changes to
 * the screen, and changes of other programs to the buffer, once for each
 * refresh, when the program calls the kernel or waits. All mappings share the
 * buffer. */
static char *fb_memory;
static size_t fb_length;
static int fb_mappings;
static void fb_copy(void) {
    if (fb_memory)
        syscall_ints("framebuffer_copy", NULL, 0, "{}");
}
static int is_fb(int fd) {
    struct fb_fix_screeninfo info;
    return is_device(fd) &&
           !wasi_ext_ioctl(
               fd, REQUEST(FBIOGET_FSCREENINFO, _IOR, struct fb_fix_screeninfo),
               &info);
}
/* The kernel gets the first color, the number of colors and the colors */
#define FB_COLORS 256
static int fb_colors(int fd, unsigned req, struct fb_cmap *map) {
    struct {
        uint32_t start, len;
        uint16_t colors[FB_COLORS][3];
    } data = {map->start, map->len};
    if (map->len > FB_COLORS)
        return fail(EINVAL);
    if (req == FBIOPUTCMAP) {
        for (int i = 0; i < map->len; i++) {
            data.colors[i][0] = map->red[i];
            data.colors[i][1] = map->green[i];
            data.colors[i][2] = map->blue[i];
        }
        return neg(wasi_ext_ioctl(fd, REQUEST(req, _IOW, data), &data));
    }
    if (neg(wasi_ext_ioctl(fd, REQUEST(req, _IOWR_POSIX, data), &data)))
        return -1;
    for (int i = 0; i < map->len; i++) {
        map->red[i] = data.colors[i][0];
        map->green[i] = data.colors[i][1];
        map->blue[i] = data.colors[i][2];
        if (map->transp)
            map->transp[i] = 0;
    }
    return 0;
}
static int fb_ioctl(int fd, unsigned req, void *arg) {
    int e;
    switch (req) {
    case FBIOGET_VSCREENINFO:
        req = REQUEST(req, _IOR, struct fb_var_screeninfo);
        return neg(wasi_ext_ioctl(fd, req, arg));
    case FBIOGET_FSCREENINFO:
        req = REQUEST(req, _IOR, struct fb_fix_screeninfo);
        return neg(wasi_ext_ioctl(fd, req, arg));
    case FBIOPUT_VSCREENINFO: /* a new mode has an empty picture */
        fb_copy();
        req = REQUEST(req, _IOWR_POSIX, struct fb_var_screeninfo);
        e = wasi_ext_ioctl(fd, req, arg);
        fb_copy();
        return neg(e);
    case FBIOPAN_DISPLAY:
        fb_copy();
        req = REQUEST(req, _IOW, struct fb_var_screeninfo);
        return neg(wasi_ext_ioctl(fd, req, arg));
    case FBIOGETCMAP:
    case FBIOPUTCMAP:
        return fb_colors(fd, req, arg);
    case FBIO_WAITFORVSYNC:
        fb_copy();
        return value_ioctl(fd, req, 0);
    }
    return value_ioctl(fd, req, arg); /* FBIOBLANK */
}

void *__real_mmap(void *, size_t, int, int, int, off_t);
int __real_munmap(void *, size_t);
void *__wrap_mmap(void *addr, size_t len, int prot, int flags, int fd,
                  off_t offset) {
    if (flags & MAP_ANON || !(flags & MAP_SHARED) || !is_fb(fd))
        return __real_mmap(addr, len, prot, flags, fd, offset);
    if (offset < 0 || offset % 4096 || flags & MAP_FIXED) {
        fail(EINVAL);
        return MAP_FAILED;
    }
    if (!fb_memory) {
        size_t length = offset + len;
        struct fb_fix_screeninfo info;
        if (!fb_ioctl(fd, FBIOGET_FSCREENINFO, &info) && info.smem_len > length)
            length = info.smem_len; /* for other mappings */
        char *p = aligned_alloc(65536, (length + 65535) & ~65535UL);
        if (!p)
            return MAP_FAILED;
        int e = syscall_ints("framebuffer_map", NULL, 0,
                             "{\"address\":%u,\"length\":%u}",
                             (unsigned)(size_t)p, (unsigned)length);
        if (e) {
            free(p);
            fail(e);
            return MAP_FAILED;
        }
        fb_length = length;
        fb_memory = p;
    } else if (offset + len > fb_length) {
        fail(EBUSY); /* the first mapping is from a smaller mode */
        return MAP_FAILED;
    }
    fb_mappings++;
    return fb_memory + offset;
}
static int in_fb(void *addr) {
    return fb_memory && (char *)addr >= fb_memory &&
           (char *)addr < fb_memory + fb_length;
}
int __wrap_munmap(void *addr, size_t len) {
    if (!in_fb(addr))
        return __real_munmap(addr, len);
    fb_copy();
    if (--fb_mappings)
        return 0;
    syscall_ints("framebuffer_unmap", NULL, 0, "{}");
    free(fb_memory);
    fb_memory = NULL;
    return 0;
}
/* The kernel has no file locks, so this only looks at the descriptor. A program
 * cannot find another program that uses the same file. */
int flock(int fd, int operation) { return fcntl(fd, F_GETFD) < 0 ? -1 : 0; }

int msync(void *addr, size_t len, int flags) {
    if (!in_fb(addr))
        return fail(ENOSYS); /* mappings of files are copies */
    fb_copy();
    return 0;
}

/* The result is the size of the data, like in Linux */
static int event_ioctl(int fd, unsigned req, void *arg) {
    unsigned number = req & 0xff, size = req >> 16 & 0x3fff;
    if (number == (EVIOCGRAB & 0xff)) {
        int value = arg != NULL; /* a number */
        return neg(wasi_ext_ioctl(fd, req, &value));
    }
    if (neg(wasi_ext_ioctl(fd, req, arg)))
        return -1;
    if (number == (EVIOCGNAME(0) & 0xff)) {
        size_t length = strnlen(arg, size) + 1;
        return length < size ? length : size;
    }
    return number >= (EVIOCGPROP(0) & 0xff) && number < 0x40 ? size : 0;
}

static int console_ioctl(int fd, unsigned req, void *arg) {
    int value = 0;
    switch (req) {
    case KDGKBMODE:
    case KDGETMODE:
    case VT_OPENQRY:
        return neg(wasi_ext_ioctl(fd, REQUEST(req, _IOR, int), arg));
    case KDGKBTYPE:
    case KDGETLED:
    case KDGKBLED:
        if (neg(wasi_ext_ioctl(fd, REQUEST(req, _IOR, int), &value)))
            return -1;
        *(char *)arg = value;
        return 0;
    case KDGKBENT:
        req = REQUEST(req, _IOWR_POSIX, struct kbentry);
        return neg(wasi_ext_ioctl(fd, req, arg));
    case KDSKBENT:
        req = REQUEST(req, _IOW, struct kbentry);
        return neg(wasi_ext_ioctl(fd, req, arg));
    case VT_GETMODE:
        req = REQUEST(req, _IOR, struct vt_mode);
        return neg(wasi_ext_ioctl(fd, req, arg));
    case VT_SETMODE:
        req = REQUEST(req, _IOW, struct vt_mode);
        return neg(wasi_ext_ioctl(fd, req, arg));
    case VT_GETSTATE:
        req = REQUEST(req, _IOR, struct vt_stat);
        return neg(wasi_ext_ioctl(fd, req, arg));
    }
    return value_ioctl(fd, req, arg);
}

int ioctl(int fd, int req, ...) {
    va_list ap;
    va_start(ap, req);
    void *arg = va_arg(ap, void *);
    va_end(ap);
    int none = 0;
    if (!fd_open(fd))
        return fail(EBADF);
    switch ((unsigned)req) {
    case TIOCSCTTY:
        if (depth) /* done when the program starts */
            return tcsetpgrp(fd, getpgrp());
        if (neg(wasi_ext_ioctl(fd, _IOW(0x54, 0x0e, 4), &none))) {
            if (errno != ENOTSUP)
                return -1;
            return tcsetpgrp(fd, getpgrp()); /* an old kernel */
        }
        return 0;
    case TIOCNOTTY:
        return neg(wasi_ext_ioctl(fd, _IOW(0x54, 0x22, 4), &none));
    case FIONREAD:
        return neg(wasi_ext_ioctl(fd, _IOR(0x54, 0x1b, 4), arg));
    case TCGETS:
        return tcgetattr(fd, arg);
    case TCSETS:
        return tcsetattr(fd, TCSANOW, arg);
    case TCSETSW:
        return tcsetattr(fd, TCSADRAIN, arg);
    case TCSETSF:
        return tcsetattr(fd, TCSAFLUSH, arg);
    case FIONBIO: {
        int flags = fcntl(fd, F_GETFL);
        flags = *(int *)arg ? flags | O_NONBLOCK : flags & ~O_NONBLOCK;
        return fcntl(fd, F_SETFL, flags);
    }
    case TIOCGPGRP:
        *(int *)arg = tcgetpgrp(fd);
        return *(int *)arg < 0 ? -1 : 0;
    case TIOCSPGRP:
        return tcsetpgrp(fd, *(int *)arg);
    case TIOCGWINSZ:
    case TIOCSWINSZ:
    case TIOCGPTN:
    case TIOCSPTLCK:
        return tty_check(fd) ? -1 : neg(wasi_ext_ioctl(fd, req, arg));
    case FBIOGET_VSCREENINFO:
    case FBIOPUT_VSCREENINFO:
    case FBIOGET_FSCREENINFO:
    case FBIOGETCMAP:
    case FBIOPUTCMAP:
    case FBIOPAN_DISPLAY:
    case FBIOBLANK:
    case FBIO_WAITFORVSYNC:
        return is_fb(fd) ? fb_ioctl(fd, req, arg) : fail(ENOTTY);
    }
    switch ((unsigned)req >> 8) {
    case 0x4b:
    case 0x56:
        return tty_check(fd) ? -1 : console_ioctl(fd, req, arg);
    }
    if (((unsigned)req >> 8 & 0xff) == 0x45 && (unsigned)req >> 30)
        return is_device(fd) ? event_ioctl(fd, req, arg) : fail(ENOTTY);
    return fail(ENOTTY);
}
int tcflush(int fd, int q) { return 0; }
int tcdrain(int fd) { return 0; }
int tcflow(int fd, int action) { return 0; }
speed_t cfgetospeed(const struct termios *t) { return B38400; }
speed_t cfgetispeed(const struct termios *t) { return B38400; }
int cfsetospeed(struct termios *t, speed_t s) { return 0; }
int cfsetispeed(struct termios *t, speed_t s) { return 0; }
void wasi_ext_cfmakeraw(struct termios *);
void cfmakeraw(struct termios *t) { wasi_ext_cfmakeraw(t); }
pid_t tcgetpgrp(int fd) {
    int pgid;
    if (tty_check(fd))
        return -1;
    return neg(wasi_ext_ioctl(fd, TIOCGPGRP_EXT, &pgid)) ? -1 : pgrp_out(pgid);
}
int tcsetpgrp(int fd, pid_t p) {
    if (tty_check(fd))
        return -1;
    if (depth) {
        frames[depth - 1].tty = fd;
        return 0;
    } /* done when the program starts */
    return neg(set_foreground(fd, p));
}
int ttyname_r(int fd, char *b, size_t n) {
    char path[32];
    if (!__wrap_isatty(fd))
        return ENOTTY;
    snprintf(path, sizeof path, "/proc/self/fd/%d", fd);
    ssize_t r = readlink(path, b, n);
    if (r <= 0) /* a kernel that does not know the name */
        r = snprintf(b, n, "/dev/ttyH0");
    if (r >= n)
        return ERANGE;
    b[r] = 0;
    return 0;
}
char *ttyname(int fd) {
    static char name[32];
    int e = ttyname_r(fd, name, sizeof name);
    if (e) {
        errno = e;
        return NULL;
    }
    return name;
}

/* ---- pseudo-terminals ---- */
int posix_openpt(int flags) { return open("/dev/ptmx", flags); }
int getpt(void) { return posix_openpt(O_RDWR | O_NOCTTY); }
int grantpt(int fd) { return 0; }
int unlockpt(int fd) { return 0; }
int ptsname_r(int fd, char *b, size_t n) {
    int number;
    if (ioctl(fd, TIOCGPTN, &number))
        return errno;
    return snprintf(b, n, "/dev/pts/%d", number) < n ? 0 : ERANGE;
}
char *ptsname(int fd) {
    static char name[32];
    int e = ptsname_r(fd, name, sizeof name);
    if (e) {
        errno = e;
        return NULL;
    }
    return name;
}
int openpty(int *master, int *slave, char *name, const struct termios *t,
            const struct winsize *w) {
    char path[32];
    int m = getpt(), sl;
    if (m < 0)
        return -1;
    if (ptsname_r(m, path, sizeof path) ||
        (sl = open(path, O_RDWR | O_NOCTTY)) < 0) {
        close(m);
        return -1;
    }
    if (t) {
        /* The driver of Linux sets these flags always */
        struct termios mode = *t;
        mode.c_cflag |= CS8 | CREAD;
        tcsetattr(sl, TCSANOW, &mode);
    }
    if (w)
        ioctl(sl, TIOCSWINSZ, w);
    if (name)
        strcpy(name, path);
    *master = m;
    *slave = sl;
    return 0;
}
int login_tty(int fd) {
    setsid();
    if (ioctl(fd, TIOCSCTTY, NULL))
        return -1;
    for (int i = 0; i < 3; i++)
        if (i != fd)
            dup2(fd, i);
    if (fd > 2)
        close(fd);
    return 0;
}

/* ---- signals ----
 * The kernel knows which signals have a handler or are ignored. It interrupts a
 * blocking call if there is a signal with a handler, then interrupted() runs
 * the handler. A program that computes finds its signals in
 * __sanitizer_cov_trace_pc(). Masks of the kernel have bit n for signal n,
 * sigset_t has bit n - 1. */
#define SIGBIT(s) (1ULL << ((s) - 1))

static unsigned handler_mask(int ignored) {
    unsigned m = 0;
    for (int s = 1; s < 32; s++)
        if (handlers[s].sa_handler != SIG_DFL &&
            (handlers[s].sa_handler == SIG_IGN) == ignored)
            m |= 1u << s;
    return m;
}
/* The kernel must keep blocked signals also, whatever their action is */
static void send_actions(void) {
    static unsigned known[2];
    unsigned b = (unsigned)(blocked << 1) & ~(1u << SIGKILL | 1u << SIGSTOP);
    unsigned m[2] = {handler_mask(0) | b, handler_mask(1) & ~b};
    if (depth || (m[0] == known[0] && m[1] == known[1]))
        return;
    int old[2];
    syscall_ints("signal_actions", old, sizeof old,
                 "{\"caught\":%u,\"ignored\":%u}", m[0], m[1]);
    known[0] = m[0];
    known[1] = m[1];
}
static void
signals_init(void) { /* get the signals that the parent told us to ignore */
    static int done;
    unsigned m[2] = {0};
    if (done)
        return;
    done = 1;
    syscall_ints("signal_actions", (int *)m, sizeof m, "{}");
    for (int s = 1; s < 32; s++)
        if (m[1] >> s & 1)
            handlers[s].sa_handler = SIG_IGN;
}
static void default_action(int s) {
    if (s == SIGCHLD || s == SIGWINCH || s == SIGURG || s == SIGCONT)
        return;
    if (s == SIGSTOP || s == SIGTSTP || s == SIGTTIN || s == SIGTTOU) {
        if (!depth)
            wasi_ext_kill(getpid(),
                          s); /* returns when the process is continued */
        return;
    }
    if (depth) {
        add_child(++fake_pid, s);
        leave(fake_pid);
    }
    wasi_ext_kill(getpid(), s);
    __real__exit(128 + s); /* init: the kernel does not stop it */
}
__attribute__((weak)) void wasi_posix_call_handler(const struct sigaction *a,
                                                   int s) {
    if (a->sa_flags & SA_SIGINFO) {
        siginfo_t i = {.si_signo = s};
        a->sa_sigaction(s, &i, NULL);
    } else
        a->sa_handler(s);
}
static int run_handlers(void) {
    int result = 0;
    if (depth)
        return 0; /* later, when the "child" is gone */
    for (int s = 1; s < _NSIG; s++) {
        if (!(pending & ~blocked & SIGBIT(s)))
            continue;
        if (!(__atomic_fetch_and(&pending, ~SIGBIT(s), __ATOMIC_SEQ_CST) &
              SIGBIT(s)))
            continue; /* another thread handles it */
        struct sigaction a = handlers[s];
        if (a.sa_handler == SIG_IGN)
            continue;
        if (a.sa_handler == SIG_DFL) {
            default_action(s);
            continue;
        }
        if (a.sa_flags & SA_RESETHAND)
            signal(s, SIG_DFL);
        sigset_t saved = blocked;
        blocked |= a.sa_mask | (a.sa_flags & SA_NODEFER ? 0 : SIGBIT(s));
        wasi_posix_call_handler(&a, s);
        blocked = saved;
        result |= a.sa_flags & SA_RESTART ? HANDLED : HANDLED | NO_RESTART;
    }
    return result;
}
static void take_signals(int wait) {
    unsigned m = 0;
    syscall_ints("take_signals", (int *)&m, sizeof m, "{\"wait\":%s}",
                 wait ? "true" : "false");
    __atomic_fetch_or(&pending, m >> 1, __ATOMIC_SEQ_CST);
}
static int interrupted(void) {
    take_signals(0);
    return run_handlers();
}

/* The compiler calls this at the start of each function
 * (-fsanitize-coverage=func,trace-pc). It is the only way to run a handler in a
 * program that does no system calls. The kernel puts signals in shared memory,
 * and sched_yield() reads it without a call to the kernel. It also waits there
 * if the process is stopped. This file and wasi-libc do not have the calls, so
 * a handler never interrupts them. */
void __sanitizer_cov_trace_pc(void) {
    static unsigned count;
    __dl_check();
    if (++count & 1023 || depth)
        return;
    int e = __wasi_sched_yield();
    if (e == __WASI_ERRNO_INTR || pending & ~blocked) {
        e = errno;
        interrupted();
        errno = e;
    }
}

int sigaction(int s, const struct sigaction *n, struct sigaction *o) {
    if (s <= 0 || s >= _NSIG || (n && (s == SIGKILL || s == SIGSTOP)))
        return fail(EINVAL);
    signals_init();
    if (o)
        *o = handlers[s];
    if (!n)
        return 0;
    handlers[s] = *n;
    send_actions();
    return 0;
}
void (*signal(int s, void (*h)(int)))(int) {
    struct sigaction n = {.sa_handler = h, .sa_flags = SA_RESTART}, o;
    return sigaction(s, &n, &o) ? SIG_ERR : o.sa_handler;
}
int raise(int s) {
    if (s < 0 || s >= _NSIG)
        return fail(EINVAL);
    signals_init();
    if (!s)
        return 0;
    if (depth) { /* handlers of the parent are not valid in the "child" */
        if (handlers[s].sa_handler == SIG_DFL)
            default_action(s);
        return 0;
    }
    __atomic_fetch_or(&pending, SIGBIT(s), __ATOMIC_SEQ_CST);
    run_handlers();
    return 0;
}
int kill(pid_t pid, int s) {
    if (pid == getpid())
        return raise(s);
    int own = !pid;
    if (!pid || pid == -INIT_PGRP) {
        pid = -getpgrp();
        if (pid == -INIT_PGRP || pid == -1)
            return fail(ESRCH); /* group 0 or 1: no way to tell the kernel */
    }
    int r = neg(wasi_ext_kill(pid, s));
    if (pid < 0)
        interrupted(); /* this process can be in the group */
    /* a shell that waits for the foreground: do not use all the CPU time if
     * nobody stops it */
    if (pid < 0 && !own && (s == SIGTTIN || s == SIGTTOU))
        usleep(100000);
    return r;
}
int killpg(pid_t pgrp, int sig) {
    return pgrp < 0 ? fail(EINVAL) : kill(-pgrp, sig);
}
int sigemptyset(sigset_t *s) {
    *s = 0;
    return 0;
}
int sigfillset(sigset_t *s) {
    *s = ~0ULL;
    return 0;
}
int sigaddset(sigset_t *s, int n) {
    *s |= 1ULL << (n - 1);
    return 0;
}
int sigdelset(sigset_t *s, int n) {
    *s &= ~(1ULL << (n - 1));
    return 0;
}
int sigismember(const sigset_t *s, int n) { return *s >> (n - 1) & 1; }
int sigisemptyset(const sigset_t *s) { return !*s; }
int sigprocmask(int how, const sigset_t *n, sigset_t *o) {
    if (o)
        *o = blocked;
    if (!n)
        return 0;
    if (how == SIG_BLOCK)
        blocked |= *n;
    else if (how == SIG_UNBLOCK)
        blocked &= ~*n;
    else if (how == SIG_SETMASK)
        blocked = *n;
    else
        return fail(EINVAL);
    signals_init();
    send_actions();
    run_handlers();
    return 0;
}
int sigpending(sigset_t *s) {
    take_signals(0);
    *s = pending & blocked;
    return 0;
}
int sigsuspend(const sigset_t *s) {
    sigset_t saved = blocked;
    blocked = *s;
    while (!(run_handlers() & HANDLED))
        take_signals(1);
    blocked = saved;
    run_handlers();
    return fail(EINTR);
}
int pause(void) { return sigsuspend(&blocked); }
int sigtimedwait(const sigset_t *set, siginfo_t *info,
                 const struct timespec *t) {
    struct timespec now, end;
    clock_gettime(CLOCK_MONOTONIC, &now);
    if (t)
        end =
            (struct timespec){now.tv_sec + t->tv_sec, now.tv_nsec + t->tv_nsec};
    for (;;) {
        take_signals(0);
        for (int s = 1; s < _NSIG; s++)
            if (pending & *set & SIGBIT(s)) {
                __atomic_fetch_and(&pending, ~SIGBIT(s), __ATOMIC_SEQ_CST);
                if (info)
                    *info = (siginfo_t){.si_signo = s};
                return s;
            }
        if (run_handlers() & HANDLED)
            return fail(EINTR);
        if (!t) {
            take_signals(1);
            continue;
        }
        clock_gettime(CLOCK_MONOTONIC, &now);
        long long left = (end.tv_sec - now.tv_sec) * 1000000000LL +
                         end.tv_nsec - now.tv_nsec;
        if (left <= 0)
            return fail(EAGAIN);
        __wasi_subscription_t in = {
            .u = {
                .tag = __WASI_EVENTTYPE_CLOCK,
                .u.clock = {.id = __WASI_CLOCKID_MONOTONIC, .timeout = left}}};
        __wasi_event_t out;
        __wasi_size_t n;
        __real___wasi_poll_oneoff(&in, &out, 1,
                                  &n); /* EINTR: look at the signals */
    }
}
struct __clockid {
    __wasi_clockid_t id;
};
const struct __clockid _CLOCK_PROCESS_CPUTIME_ID = {
    __WASI_CLOCKID_PROCESS_CPUTIME_ID};
const struct __clockid _CLOCK_THREAD_CPUTIME_ID = {
    __WASI_CLOCKID_THREAD_CPUTIME_ID};
/* The one of wasi-libc fails with ENOTSUP if there is a signal */
int clock_nanosleep(clockid_t clock, int flags, const struct timespec *t,
                    struct timespec *left) {
    struct timespec now, end = *t;
    if (t->tv_sec < 0 || t->tv_nsec < 0 || t->tv_nsec >= 1000000000)
        return EINVAL;
    if (clock != CLOCK_REALTIME && clock != CLOCK_MONOTONIC)
        return ENOTSUP;
    if (!(flags & TIMER_ABSTIME)) {
        clock = CLOCK_MONOTONIC;
        clock_gettime(clock, &now);
        end.tv_sec += now.tv_sec;
        end.tv_nsec += now.tv_nsec;
    }
    for (;;) {
        clock_gettime(clock, &now);
        long long ns = (end.tv_sec - now.tv_sec) * 1000000000LL + end.tv_nsec -
                       now.tv_nsec;
        if (ns <= 0)
            return 0;
        __wasi_subscription_t in = {
            .u = {.tag = __WASI_EVENTTYPE_CLOCK,
                  .u.clock = {.id = __WASI_CLOCKID_MONOTONIC, .timeout = ns}}};
        __wasi_event_t out;
        __wasi_size_t n;
        if (__wasi_poll_oneoff(&in, &out, 1, &n) == EINTR) {
            clock_gettime(clock, &now);
            ns = (end.tv_sec - now.tv_sec) * 1000000000LL + end.tv_nsec -
                 now.tv_nsec;
            if (ns < 0)
                ns = 0;
            if (left && !(flags & TIMER_ABSTIME))
                *left = (struct timespec){ns / 1000000000, ns % 1000000000};
            return EINTR;
        }
    }
}
int sigwaitinfo(const sigset_t *set, siginfo_t *info) {
    return sigtimedwait(set, info, NULL);
}
int sigwait(const sigset_t *set, int *s) {
    *s = sigtimedwait(set, NULL, NULL);
    return *s < 0 ? errno : 0;
}
int __libc_current_sigrtmin(void) { return 35; }
int __libc_current_sigrtmax(void) { return _NSIG - 1; }
char *strsignal(int s) {
    static const char *const n[] = {0,
                                    "Hangup",
                                    "Interrupt",
                                    "Quit",
                                    "Illegal instruction",
                                    "Trap",
                                    "Aborted",
                                    "Bus error",
                                    "Floating point exception",
                                    "Killed",
                                    "User signal 1",
                                    "Segmentation fault",
                                    "User signal 2",
                                    "Broken pipe",
                                    "Alarm clock",
                                    "Terminated",
                                    "Stack fault",
                                    "Child exited",
                                    "Continued",
                                    "Stopped (signal)",
                                    "Stopped",
                                    "Stopped (tty input)",
                                    "Stopped (tty output)"};
    return (char *)(s > 0 && s < 23 ? n[s] : "Unknown signal");
}
/* times in milliseconds, value < 0: only read */
static void set_timer(double value, double interval, unsigned old[2]) {
    old[0] = old[1] = 0;
    if (depth)
        return; /* it would be the timer of the parent */
    if (value < 0)
        syscall_ints("set_timer", (int *)old, 8, "{}");
    else
        syscall_ints("set_timer", (int *)old, 8,
                     "{\"value\":%.0f,\"interval\":%.0f}", value, interval);
}
unsigned alarm(unsigned s) {
    unsigned old[2];
    set_timer(s * 1e3, 0, old);
    return old[0] / 1000 +
           (old[0] % 1000 >= 500 || (old[0] && old[0] < 1000)); /* as Linux */
}
static double to_ms(struct timeval t) {
    return t.tv_sec * 1e3 + (t.tv_usec + 999) / 1000;
}
static struct timeval from_ms(unsigned ms) {
    return (struct timeval){ms / 1000, ms % 1000 * 1000};
}
int setitimer(int which, const struct itimerval *n, struct itimerval *o) {
    unsigned old[2];
    if (which != ITIMER_REAL)
        return fail(EINVAL);
    set_timer(n ? to_ms(n->it_value) : -1, n ? to_ms(n->it_interval) : 0, old);
    if (o)
        *o = (struct itimerval){from_ms(old[1]), from_ms(old[0])};
    return 0;
}
int getitimer(int which, struct itimerval *o) {
    return setitimer(which, NULL, o);
}

/* ---- identity ---- */
pid_t getpid(void) {
    if (my_pid < 0)
        my_pid = wasi_ext_getpid();
    return my_pid;
}
static int proc_scan(const char *path, const char *fmt, ...) {
    char buf[1024], *p = buf;
    int fd = __real_open(path, O_RDONLY);
    if (fd < 0)
        return -1;
    ssize_t n = read(fd, buf, sizeof buf - 1);
    __real_close(fd);
    buf[n > 0 ? n : 0] = 0;
    if (fmt[0] == ')') {
        p = strrchr(buf, ')');
        if (!p)
            return -1;
        p++;
        fmt++;
    } /* the name can have spaces */
    va_list ap;
    va_start(ap, fmt);
    n = vsscanf(p, fmt, ap);
    va_end(ap);
    return n;
}
pid_t getppid(void) {
    int p = 0;
    if (depth)
        return getpid();
    proc_scan("/proc/self/stat", ") %*c %d", &p);
    return p;
}
pid_t getpgid(pid_t p) {
    int g, e = syscall_ints("getpgid", &g, sizeof g, "{\"pid\":%d}", p);
    return e ? fail(e) : pgrp_out(g);
}
pid_t getpgrp(void) { return getpgid(0); }
int setpgid(pid_t p, pid_t g) {
    if (depth && !p) { /* getpid() in the "child" is the parent: it means the
                          child's own group */
        frames[depth - 1].pgid = g == getpid() ? 0 : g;
        return 0;
    }
    int e = setpgid_kernel(p, g);
    return e ? fail(e) : 0;
}
pid_t setpgrp(void) { return setpgid(0, 0); }
pid_t setsid(void) {
    if (depth) {
        frames[depth - 1].session = 1;
        frames[depth - 1].pgid = 0;
        return getpid();
    }
    int e = syscall_ints("setsid", NULL, 0, "{}");
    if (e)
        return fail(e);
    is_session_leader = 1;
    return getpid();
}
pid_t getsid(pid_t p) {
    char path[32];
    int s;
    snprintf(path, sizeof path, "/proc/%d/stat", p ? p : getpid());
    return proc_scan(path, ") %*c %*d %*d %d", &s) == 1 ? s : fail(ESRCH);
}
uid_t getuid(void) { return 0; }
uid_t geteuid(void) { return 0; }
gid_t getgid(void) { return 0; }
gid_t getegid(void) { return 0; }
int setuid(uid_t u) { return 0; }
int setgid(gid_t g) { return 0; }
int seteuid(uid_t u) { return 0; }
int setegid(gid_t g) { return 0; }
int getgroups(int n, gid_t *g) {
    if (n)
        g[0] = 0;
    return 1;
}
int setgroups(size_t n, const gid_t *g) { return 0; }
int initgroups(const char *u, gid_t g) { return 0; }
int getgrouplist(const char *u, gid_t g, gid_t *l, int *n) {
    if (*n < 1) {
        *n = 1;
        return -1;
    }
    l[0] = g;
    return *n = 1;
}
struct passwd *getpwuid(uid_t u) {
    static struct passwd p;
    if (u)
        return NULL;
    p = (struct passwd){getenv("USER"), "",           0, 0, "",
                        getenv("HOME"), "/usr/bin/sh"};
    if (!p.pw_name)
        p.pw_name = "root";
    if (!p.pw_dir)
        p.pw_dir = "/";
    return &p;
}
struct passwd *getpwnam(const char *n) {
    struct passwd *p = getpwuid(0);
    return strcmp(p->pw_name, n) ? NULL : p;
}
/* The strings do not change */
int getpwuid_r(uid_t u, struct passwd *p, char *buffer, size_t size,
               struct passwd **result) {
    struct passwd *found = getpwuid(u);
    if (found)
        *p = *found;
    *result = found ? p : NULL;
    return 0;
}
int getpwnam_r(const char *n, struct passwd *p, char *buffer, size_t size,
               struct passwd **result) {
    struct passwd *found = getpwnam(n);
    if (found)
        *p = *found;
    *result = found ? p : NULL;
    return 0;
}
struct group *getgrgid(gid_t g) {
    static struct group r = {"root", "", 0, NULL};
    return g ? NULL : &r;
}
struct group *getgrnam(const char *n) {
    return strcmp(n, "root") ? NULL : getgrgid(0);
}
/* The only user and the only group */
static int next_user, next_group;
void setpwent(void) { next_user = 0; }
void endpwent(void) { next_user = 0; }
struct passwd *getpwent(void) { return next_user++ ? NULL : getpwuid(0); }
void setgrent(void) { next_group = 0; }
void endgrent(void) { next_group = 0; }
struct group *getgrent(void) { return next_group++ ? NULL : getgrgid(0); }

/* ---- files ---- */
static mode_t mask = 022;
mode_t umask(mode_t m) {
    mode_t o = mask;
    mask = m & 0777;
    return o;
}
int __wrap_chmod(const char *p, mode_t m) {
    struct stat s;
    return stat(p, &s);
}
int __wrap_fchmod(int fd, mode_t m) { return 0; }
int chown(const char *p, uid_t u, gid_t g) { return 0; }
int lchown(const char *p, uid_t u, gid_t g) { return 0; }
int fchown(int fd, uid_t u, gid_t g) { return 0; }
/* the kernel needs an absolute path */
static int absolute(const char *p, char out[PATH_MAX]) {
    if (*p == '/')
        *out = 0;
    else if (!getcwd(out, PATH_MAX - 1))
        return -1;
    else
        strcat(out, "/");
    if (strlen(out) + strlen(p) >= PATH_MAX)
        return fail(ENAMETOOLONG);
    strcat(out, p);
    return 0;
}
int mknod(const char *p, mode_t m, dev_t d) {
    char path[PATH_MAX];
    if (absolute(p, path))
        return -1;
    return neg(wasi_ext_mknod(path, S_ISFIFO(m) ? -1 : (int)d));
}
int mkfifo(const char *p, mode_t m) { return mknod(p, S_IFIFO, 0); }
#define BLOCK_SIZE 4096
int __wrap_statvfs(const char *p, struct statvfs *s) {
    char path[PATH_MAX];
    uint64_t size[2]; /* total, free */
    if (absolute(p, path))
        return -1;
    char *request = NULL;
    size_t length;
    FILE *r = open_memstream(&request, &length);
    if (!r)
        return -1;
    fputs("{\"path\":", r);
    put_string(r, path, strlen(path));
    fputc('}', r);
    if (fclose(r)) {
        free(request);
        return fail(ENOMEM);
    }
    int e = __syscall("statfs", request, (uint8_t *)size, sizeof size);
    free(request);
    if (e)
        return fail(e);
    memset(s, 0, sizeof *s);
    s->f_bsize = s->f_frsize = BLOCK_SIZE;
    s->f_bfree = s->f_bavail = size[1] / BLOCK_SIZE;
    s->f_blocks =
        s->f_bfree + (size[0] - size[1] + BLOCK_SIZE - 1) / BLOCK_SIZE;
    s->f_namemax = NAME_MAX;
    return 0;
}
int statfs(const char *p, struct statfs *s) {
    struct statvfs v;
    if (__wrap_statvfs(p, &v))
        return -1;
    *s = (struct statfs){.f_bsize = v.f_bsize,
                         .f_frsize = v.f_frsize,
                         .f_blocks = v.f_blocks,
                         .f_bfree = v.f_bfree,
                         .f_bavail = v.f_bavail,
                         .f_namelen = v.f_namemax};
    return 0;
}
/* ---- mounts ---- */
int mount(const char *source, const char *target, const char *type,
          unsigned long flags, const void *data) {
    char s[PATH_MAX] = "", t[PATH_MAX];
    /* a name without "/" is not a device: "none", "vfs" */
    if ((source && strchr(source, '/') && absolute(source, s)) ||
        absolute(target, t))
        return -1;
    return neg(wasi_ext_mount(-1, s, -1, t, type ? type : "", flags,
                              data ? data : ""));
}
int umount2(const char *target, int flags) {
    char t[PATH_MAX];
    return absolute(target, t) ? -1 : neg(wasi_ext_umount(t));
}
int umount(const char *target) { return umount2(target, 0); }
FILE *setmntent(const char *path, const char *mode) {
    return fopen(path, mode);
}
int endmntent(FILE *f) {
    if (f)
        fclose(f);
    return 1;
}
static char *mount_field(char **p) { /* spaces are written as \040 */
    char *start = *p + strspn(*p, " \t"), *in = start, *out = start;
    for (; *in && !strchr(" \t\n", *in); in++)
        if (*in == '\\' && in[1] >= '0' && in[1] <= '3' && in[2] && in[3]) {
            *out++ = (in[1] - '0') << 6 | (in[2] - '0') << 3 | (in[3] - '0');
            in += 3;
        } else
            *out++ = *in;
    *p = *in ? in + 1 : in;
    *out = 0;
    return start;
}
struct mntent *getmntent_r(FILE *f, struct mntent *m, char *buf, int size) {
    char *p;
    do {
        if (!fgets(buf, size, f))
            return NULL;
        p = buf + strspn(buf, " \t");
    } while (*p == '#' || *p == '\n');
    m->mnt_fsname = mount_field(&p);
    m->mnt_dir = mount_field(&p);
    m->mnt_type = mount_field(&p);
    m->mnt_opts = mount_field(&p);
    m->mnt_freq = m->mnt_passno = 0;
    sscanf(p, "%d %d", &m->mnt_freq, &m->mnt_passno);
    return m;
}
struct mntent *getmntent(FILE *f) {
    static struct mntent m;
    static char buf[PATH_MAX + 256];
    return getmntent_r(f, &m, buf, sizeof buf);
}
int addmntent(FILE *f, const struct mntent *m) {
    return 1;
} /* the kernel has the list */
char *hasmntopt(const struct mntent *m, const char *opt) {
    return strstr(m->mnt_opts, opt);
}
void sync(void) {}
static int tmpname(char *t) {
    size_t l = strlen(t);
    unsigned r;
    if (l < 6 || strcmp(t + l - 6, "XXXXXX"))
        return fail(EINVAL);
    getentropy(&r, sizeof r);
    for (int i = 1; i <= 6; i++, r /= 36)
        t[l - i] = "0123456789abcdefghijklmnopqrstuvwxyz"[r % 36];
    return 0;
}
int mkstemp(char *t) {
    return tmpname(t) ? -1 : __wrap_open(t, O_RDWR | O_CREAT | O_EXCL);
}
char *mkdtemp(char *t) { return tmpname(t) || mkdir(t, 0700) ? NULL : t; }
char *mktemp(char *t) {
    tmpname(t);
    return t;
}

/* ---- limits, time ---- */
extern long __real_sysconf(int);
static int count_processors(void) {
    char line[64];
    int n = 0;
    FILE *f = fopen("/proc/cpuinfo", "r");
    if (!f)
        return 1;
    while (fgets(line, sizeof line, f))
        n += !strncmp(line, "processor", 9);
    fclose(f);
    return n ? n : 1;
}
long __wrap_sysconf(int name) {
    if (name == _SC_CLK_TCK)
        return 1000; /* unit of times in /proc */
    if (name == _SC_NPROCESSORS_ONLN || name == _SC_NPROCESSORS_CONF)
        return count_processors();
    if (name == _SC_OPEN_MAX)
        return MAX_FD;
    return __real_sysconf(name);
}
int sysinfo(struct sysinfo *s) {
    double up = 0, load[3] = {0};
    unsigned long total = 0, available = 0;
    int procs = 0;
    memset(s, 0, sizeof *s);
    proc_scan("/proc/uptime", "%lf", &up);
    proc_scan("/proc/loadavg", "%lf %lf %lf %*d/%d", &load[0], &load[1],
              &load[2], &procs);
    proc_scan("/proc/meminfo", "MemTotal: %lu kB MemFree: %lu", &total,
              &available); /* only in Chromium */
    s->uptime = up;
    for (int i = 0; i < 3; i++)
        s->loads[i] = load[i] * (1 << SI_LOAD_SHIFT);
    s->totalram = total;
    s->freeram = available;
    s->mem_unit = 1024;
    s->procs = procs;
    return 0;
}
int getloadavg(double load[], int n) {
    double all[3];
    if (n < 0 || proc_scan("/proc/loadavg", "%lf %lf %lf", &all[0], &all[1],
                           &all[2]) < 3)
        return -1;
    if (n > 3)
        n = 3;
    memcpy(load, all, n * sizeof *load);
    return n;
}
int getrlimit(int r, struct rlimit *l) {
    l->rlim_cur = l->rlim_max = r == RLIMIT_NOFILE ? MAX_FD : RLIM_INFINITY;
    return 0;
}
int setrlimit(int r, const struct rlimit *l) { return 0; }
int getpriority(int which, unsigned who) { return 0; }
int setpriority(int which, unsigned who, int priority) {
    return priority ? fail(EPERM) : 0;
}
#ifndef _REENTRANT
void flockfile(FILE *f) {}
int ftrylockfile(FILE *f) { return 0; }
void funlockfile(FILE *f) {}
#endif

char *getlogin(void) {
    struct passwd *p = getpwuid(getuid());
    return p ? p->pw_name : 0;
}
/* The terminal of the process, or the standard input if there is none */
char *getpass(const char *prompt) {
    static char password[128];
    struct termios saved, quiet;
    int tty = open("/dev/tty", O_RDWR | O_CLOEXEC);
    int in = tty < 0 ? 0 : tty, out = tty < 0 ? 2 : tty;
    int terminal = !tcgetattr(in, &saved);
    if (terminal) {
        quiet = saved;
        quiet.c_lflag = (quiet.c_lflag & ~ECHO) | ICANON | ISIG;
        tcsetattr(in, TCSAFLUSH, &quiet);
    }
    write(out, prompt, strlen(prompt));
    ssize_t n = read(in, password, sizeof password - 1);
    if (terminal) {
        write(out, "\n", 1);
        tcsetattr(in, TCSAFLUSH, &saved);
    }
    if (tty >= 0)
        close(tty);
    password[n < 0 ? 0 : n] = 0;
    password[strcspn(password, "\r\n")] = 0;
    return n < 0 ? 0 : password;
}
void tzset(void) {} /* only UTC */
int settimeofday(const struct timeval *t, const void *z) { return fail(EPERM); }
int clock_settime(clockid_t clock, const struct timespec *t) {
    return fail(EPERM);
}
int sched_getaffinity(pid_t p, size_t n, void *m) {
    memset(m, 0, n);
    for (int i = count_processors(); i--;)
        if (i / 8 < n)
            ((char *)m)[i / 8] |= 1 << i % 8;
    return 0;
}
/* Restart: load the page again. Halt and power off: end init, all processes
 * stop with it. */
int reboot(int command) {
    if (command == RB_AUTOBOOT) {
        int fd = __real_open("/proc/sys/reset", O_WRONLY);
        if (fd < 0)
            return -1;
        write(fd, "1", 1);
        for (;;)
            usleep(1000000);
    }
    if (command != (int)RB_HALT_SYSTEM && command != (int)RB_POWER_OFF)
        return fail(EINVAL);
    if (getpid() > 1)
        return neg(wasi_ext_kill(1, SIGKILL));
    return 0; /* init exits after this call */
}

/* The first line of /etc/hostname, 0: there is no such file. */
static int host_name(char *name, size_t size) {
    char text[HOST_NAME_MAX + 1];
    int e = errno;
    int fd = __real_open("/etc/hostname", O_RDONLY);
    ssize_t n = fd < 0 ? -1 : read(fd, text, sizeof text - 1);
    if (fd >= 0)
        close(fd);
    errno = e;
    if (n <= 0)
        return 0;
    text[n] = 0;
    text[strcspn(text, " \t\r\n")] = 0;
    if (*text && size)
        strlcpy(name, text, size);
    return *text != 0;
}

int __wrap_gethostname(char *name, size_t size) {
    return host_name(name, size) ? 0 : __real_gethostname(name, size);
}

/* /proc/version has "jswasi version <release> <time of the build>". Old kernels
 * do not have this file, they get the same names as in wasi-libc. */
int uname(struct utsname *u) {
    *u = (struct utsname){"wasi", "(none)", "0.0.0", "0.0.0", "wasm32"};
    host_name(u->nodename, sizeof u->nodename);
    char text[256], *next, *name, *release;
    int e = errno;
    int fd = __real_open("/proc/version", O_RDONLY);
    ssize_t n = fd < 0 ? -1 : read(fd, text, sizeof text - 1);
    if (fd >= 0)
        close(fd);
    errno = e;
    if (n <= 0)
        return 0;
    text[n] = 0;
    if ((name = strtok_r(text, " \n", &next)) && strtok_r(NULL, " \n", &next) &&
        (release = strtok_r(NULL, " \n", &next))) {
        next[strcspn(next, "\n")] = 0;
        strlcpy(u->sysname, name, sizeof u->sysname);
        strlcpy(u->release, release, sizeof u->release);
        strlcpy(u->version, next, sizeof u->version);
    }
    return 0;
}

/* ---- kernel log, see sys/klog.h ---- */
int klogctl(int type, char *buf, int size) {
    int n;
    if (type < 0 || type > 10 || size < 0 || (!buf && (type == 3 || type == 4)))
        return fail(EINVAL);
    int *out = malloc(size + sizeof n); /* the length and the text */
    if (!out)
        return -1;
    int e = syscall_ints("klogctl", out, size + sizeof n,
                         "{\"type\":%d,\"size\":%d}", type, size);
    n = e ? 0 : *out;
    if (!e && (type == 3 || type == 4))
        memcpy(buf, out + 1, n);
    free(out);
    return e ? fail(e) : n;
}

/* ---- shared memory, see sys/shm.h ---- */
int shmget(key_t key, size_t size, int flags) {
    int id;
    if (size > INT_MAX)
        return fail(EINVAL);
    int e = syscall_ints("shmget", &id, sizeof id,
                         "{\"key\":%d,\"size\":%d,\"flags\":%d}", key,
                         (int)size, flags);
    return e ? fail(e) : id;
}
int shmctl(int id, int command, struct shmid_ds *s) {
    int r[9];
    if (command != IPC_STAT && command != IPC_RMID && command != IPC_SET)
        return fail(EINVAL);
    int e = syscall_ints("shmctl", r, sizeof r, "{\"id\":%d,\"isRemoval\":%s}",
                         id, command == IPC_RMID ? "true" : "false");
    if (e)
        return fail(e);
    if (command == IPC_STAT) {
        *s = (struct shmid_ds){.shm_segsz = r[0],
                               .shm_nattch = r[3],
                               .shm_cpid = r[4],
                               .shm_lpid = r[5],
                               .shm_atime = r[6],
                               .shm_dtime = r[7],
                               .shm_ctime = r[8]};
        s->shm_perm.__key = r[1];
        s->shm_perm.mode = r[2];
        s->shm_perm.uid = s->shm_perm.cuid = getuid();
        s->shm_perm.gid = s->shm_perm.cgid = getgid();
    }
    return 0;
}
void *shmat(int id, const void *address, int flags) {
    struct shmid_ds s;
    if (shmctl(id, IPC_STAT, &s))
        return (void *)-1;
    if (address) { /* the program can not choose it */
        fail(EINVAL);
        return (void *)-1;
    }
    void *p = aligned_alloc(65536, (s.shm_segsz + 65535) & ~65535UL);
    if (!p)
        return (void *)-1;
    int r[2];
    int e = syscall_ints(
        "shmat", r, sizeof r, "{\"id\":%d,\"address\":%u,\"isReadOnly\":%s}",
        id, (unsigned)(uintptr_t)p, flags & SHM_RDONLY ? "true" : "false");
    if (e) {
        free(p);
        fail(e);
        return (void *)-1;
    }
    return p;
}
int shmdt(const void *address) {
    int e = syscall_ints("shmdt", NULL, 0, "{\"address\":%u}",
                         (unsigned)(uintptr_t)address);
    if (e)
        return fail(e);
    free((void *)address);
    return 0;
}
key_t ftok(const char *path, int id) {
    struct stat s;
    if (stat(path, &s))
        return -1;
    return (s.st_ino & 0xffff) | (s.st_dev & 0xff) << 16 | (id & 0xffu) << 24;
}

int getdtablesize(void) { return sysconf(_SC_OPEN_MAX); }

/* ---- select ---- */
static int select_fds(int n, fd_set *r, fd_set *w, fd_set *e, int timeout) {
    if (n < 0 || n > FD_SETSIZE)
        return fail(EINVAL);
    struct pollfd fds[n ? n : 1];
    int count = 0;
    for (int fd = 0; fd < n; fd++) {
        short events = (r && FD_ISSET(fd, r) ? POLLIN : 0) |
                       (w && FD_ISSET(fd, w) ? POLLOUT : 0);
        if (events)
            fds[count++] = (struct pollfd){fd, events};
        else if (e && FD_ISSET(fd, e) && !fd_open(fd))
            return fail(EBADF);
    }
    if (!count) { /* poll() of wasi-libc needs a descriptor */
        if (timeout < 0)
            return pause();
        struct timespec t = {timeout / 1000, timeout % 1000 * 1000000};
        if (nanosleep(&t, NULL))
            return -1;
    } else if (poll(fds, count, timeout) < 0)
        return -1;
    for (int i = 0; i < count; i++)
        if (fds[i].revents & POLLNVAL)
            return fail(EBADF);
    if (r)
        FD_ZERO(r);
    if (w)
        FD_ZERO(w);
    if (e)
        FD_ZERO(e);
    int ready = 0;
    for (int i = 0; i < count; i++) {
        if (fds[i].events & POLLIN &&
            fds[i].revents & (POLLIN | POLLHUP | POLLERR)) {
            FD_SET(fds[i].fd, r);
            ready++;
        }
        if (fds[i].events & POLLOUT && fds[i].revents & (POLLOUT | POLLERR)) {
            FD_SET(fds[i].fd, w);
            ready++;
        }
    }
    return ready;
}
static int milliseconds(time_t seconds, long nanoseconds) {
    if (seconds >= INT_MAX / 1000)
        return INT_MAX;
    return seconds * 1000 + (nanoseconds + 999999) / 1000000;
}
int select(int n, fd_set *restrict r, fd_set *restrict w, fd_set *restrict e,
           struct timeval *restrict t) {
    if (t && (t->tv_sec < 0 || t->tv_usec < 0))
        return fail(EINVAL);
    return select_fds(n, r, w, e,
                      t ? milliseconds(t->tv_sec, t->tv_usec * 1000) : -1);
}
int pselect(int n, fd_set *restrict r, fd_set *restrict w, fd_set *restrict e,
            const struct timespec *restrict t, const sigset_t *restrict mask) {
    sigset_t old;
    if (mask)
        sigprocmask(SIG_SETMASK, mask, &old);
    int result =
        select_fds(n, r, w, e, t ? milliseconds(t->tv_sec, t->tv_nsec) : -1);
    if (mask) {
        int error = errno;
        sigprocmask(SIG_SETMASK, &old, NULL);
        errno = error;
    }
    return result;
}

/* ---- sockets: only AF_UNIX, there is no network ---- */
static int socket_call(const char *op, int fd, const char *member, int *out,
                       size_t size) {
    char args[2 * PATH_MAX];
    snprintf(args, sizeof args, "{\"op\":\"%s\",\"fd\":%d%s}", op, fd, member);
    return __syscall("socket", args, (uint8_t *)out, size);
}
static int socket_type(int domain, int type) {
    if (domain != AF_UNIX)
        return EAFNOSUPPORT;
    type &= ~(SOCK_CLOEXEC | SOCK_NONBLOCK);
    return type == SOCK_STREAM || type == SOCK_SEQPACKET ? 0 : EPROTONOSUPPORT;
}
static int is_packet_type(int type) {
    return (type & ~(SOCK_CLOEXEC | SOCK_NONBLOCK)) == SOCK_SEQPACKET;
}
static int new_socket(int fd, int type) {
    if (type & SOCK_CLOEXEC)
        set_cloexec(fd, 1);
    if (type & SOCK_NONBLOCK)
        fcntl(fd, F_SETFL, O_NONBLOCK);
    return new_fd(fd);
}
/* Kernels before inotify have only SOCK_STREAM */
static int create_sockets(const char *op, const char *packet_op, int type,
                          int *out, size_t size) {
    if (!is_packet_type(type))
        return socket_call(op, -1, "", out, size);
    return socket_call(packet_op, -1, "", out, size) ? EPROTONOSUPPORT : 0;
}
int socket(int domain, int type, int protocol) {
    int fd, e = socket_type(domain, type);
    if (e ||
        (e = create_sockets("socket", "packet_socket", type, &fd, sizeof fd)))
        return fail(e);
    return new_socket(fd, type);
}
int socketpair(int domain, int type, int protocol, int fds[2]) {
    int e = socket_type(domain, type);
    if (e ||
        (e = create_sockets("pair", "packet_pair", type, fds, 2 * sizeof *fds)))
        return fail(e);
    new_socket(fds[0], type);
    new_socket(fds[1], type);
    return 0;
}
static int named_socket_call(const char *op, int fd, const struct sockaddr *a,
                             socklen_t n) {
    char name[sizeof((struct sockaddr_un *)0)->sun_path + 1] = "";
    char path[PATH_MAX], *member = NULL;
    size_t size;
    if (a->sa_family != AF_UNIX)
        return fail(EAFNOSUPPORT);
    size_t offset = offsetof(struct sockaddr_un, sun_path);
    if (n > offset)
        memcpy(name, (const char *)a + offset,
               n - offset < sizeof name ? n - offset : sizeof name - 1);
    if (!*name) /* no abstract names, so nobody listens there */
        return fail(!strcmp(op, "connect") ? ECONNREFUSED : EINVAL);
    if (absolute(name, path))
        return -1;
    FILE *m = open_memstream(&member, &size);
    if (!m)
        return fail(ENOMEM);
    put_member(m, "path", path);
    fclose(m);
    int e = socket_call(op, fd, member, NULL, 0);
    free(member);
    return e ? fail(e) : 0;
}
int bind(int fd, const struct sockaddr *a, socklen_t n) {
    return named_socket_call("bind", fd, a, n);
}
int connect(int fd, const struct sockaddr *a, socklen_t n) {
    return named_socket_call("connect", fd, a, n);
}
int listen(int fd, int backlog) {
    int e = socket_call("listen", fd, "", NULL, 0);
    return e ? fail(e) : 0;
}
int accept4(int fd, struct sockaddr *a, socklen_t *n, int flags) {
    int new, e;
    while ((e = socket_call("accept", fd, "", &new, sizeof new)) == EINTR)
        if (interrupted() & NO_RESTART)
            break;
    if (e)
        return fail(e);
    if (a && n && *n >= sizeof a->sa_family) {
        a->sa_family = AF_UNIX;
        *n = sizeof a->sa_family;
    }
    return new_socket(new, flags);
}
int accept(int fd, struct sockaddr *a, socklen_t *n) {
    return accept4(fd, a, n, 0);
}
/* ---- inotify ---- */
static int inotify_call(const char *op, const char *members, int *out) {
    char args[2 * PATH_MAX];
    snprintf(args, sizeof args, "{\"op\":\"%s\"%s}", op, members);
    return __syscall("inotify", args, (uint8_t *)out, sizeof *out);
}
int inotify_init1(int flags) {
    /* Older kernels end a program that uses it. They also do not have this
     * file. */
    struct stat st;
    if (__real_stat("/proc/self/linux_mountinfo", &st))
        return fail(ENOSYS);
    int fd, e = flags & ~(IN_CLOEXEC | IN_NONBLOCK)
                    ? EINVAL
                    : inotify_call("init", "", &fd);
    if (e)
        return fail(e);
    return new_socket(fd, (flags & IN_CLOEXEC ? SOCK_CLOEXEC : 0) |
                              (flags & IN_NONBLOCK ? SOCK_NONBLOCK : 0));
}
int inotify_init(void) { return inotify_init1(0); }
int inotify_add_watch(int fd, const char *path, uint32_t mask) {
    char full_path[PATH_MAX], *members = NULL;
    size_t size;
    int watch, e;
    if (absolute(path, full_path))
        return -1;
    FILE *m = open_memstream(&members, &size);
    if (!m)
        return fail(ENOMEM);
    fprintf(m, ",\"fd\":%d,\"mask\":%u", fd, (unsigned)mask);
    put_member(m, "path", full_path);
    fclose(m);
    e = inotify_call("add", members, &watch);
    free(members);
    return e ? fail(e) : watch;
}
int inotify_rm_watch(int fd, int watch) {
    char members[48];
    int out;
    snprintf(members, sizeof members, ",\"fd\":%d,\"watch\":%d", fd, watch);
    int e = inotify_call("remove", members, &out);
    return e ? fail(e) : 0;
}

int shutdown(int fd, int how) {
    char member[16];
    snprintf(member, sizeof member, ",\"how\":%d", how);
    int e = socket_call("shutdown", fd, member, NULL, 0);
    return e ? fail(e) : 0;
}
int setsockopt(int fd, int level, int name, const void *v, socklen_t n) {
    return fd_open(fd) ? 0 : fail(EBADF);
}
int getsockopt(int fd, int level, int name, void *v, socklen_t *n) {
    if (!fd_open(fd))
        return fail(EBADF);
    memset(v, 0, *n); /* no error, user root */
    if (level != SOL_SOCKET || *n < sizeof(int))
        return 0;
    if (name == SO_TYPE) {
        /* There is no file type for SOCK_SEQPACKET, the kernel uses this one */
        __wasi_fdstat_t s;
        *(int *)v = !__wasi_fd_fdstat_get(fd, &s) &&
                            s.fs_filetype == __WASI_FILETYPE_SOCKET_DGRAM
                        ? SOCK_SEQPACKET
                        : SOCK_STREAM;
    } else if (name == SO_RCVBUF || name == SO_SNDBUF)
        *(int *)v = 65536; /* capacity of a pipe in the kernel */
    return 0;
}
static int unnamed(int fd, struct sockaddr *a, socklen_t *n) {
    struct stat st;
    if (fstat(fd, &st))
        return -1;
    if (!S_ISSOCK(st.st_mode))
        return fail(ENOTSOCK);
    if (*n >= sizeof a->sa_family)
        a->sa_family = AF_UNIX;
    *n = sizeof a->sa_family;
    return 0;
}
int getsockname(int fd, struct sockaddr *a, socklen_t *n) {
    return unnamed(fd, a, n);
}
int getpeername(int fd, struct sockaddr *a, socklen_t *n) {
    return unnamed(fd, a, n);
}
/* Descriptors arrive with the first byte that is written after "pass_fds" */
ssize_t sendmsg(int fd, const struct msghdr *m, int flags) {
    struct msghdr header = *m;
    for (struct cmsghdr *c = CMSG_FIRSTHDR(&header); c;
         c = CMSG_NXTHDR(&header, c)) {
        if (c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_RIGHTS)
            continue;
        const int *fds = (const int *)CMSG_DATA(c);
        int count = (c->cmsg_len - CMSG_LEN(0)) / sizeof *fds;
        char member[16 + 12 * 64];
        int size = snprintf(member, sizeof member, ",\"fds\":[");
        if (count > 64)
            return fail(EINVAL);
        for (int i = 0; i < count; i++)
            size += snprintf(member + size, sizeof member - size, "%s%d",
                             i ? "," : "", fds[i]);
        snprintf(member + size, sizeof member - size, "]");
        int e = socket_call("pass_fds", fd, member, NULL, 0);
        if (e)
            return fail(e);
    }
    __wasi_size_t done;
    __wasi_errno_t e = restart_fd_write(fd, (const __wasi_ciovec_t *)m->msg_iov,
                                        m->msg_iovlen, &done);
    if (e == EPIPE && !(flags & MSG_NOSIGNAL))
        raise(SIGPIPE);
    return e ? fail(e) : done;
}
ssize_t recvmsg(int fd, struct msghdr *m, int flags) {
    __wasi_size_t done;
    if (flags & MSG_PEEK)
        return fail(EOPNOTSUPP);
    __wasi_errno_t e = restart_fd_read(fd, (const __wasi_iovec_t *)m->msg_iov,
                                       m->msg_iovlen, &done);
    if (e)
        return fail(e);
    m->msg_flags = 0;
    size_t space = m->msg_controllen;
    m->msg_controllen = 0;
    if (!m->msg_control || space < CMSG_SPACE(sizeof(int)))
        return done;
    int result[1 + 64] = {0}; /* the number of descriptors and descriptors */
    size_t max = (space - CMSG_LEN(0)) / sizeof(int);
    if (max > 64)
        max = 64;
    if (socket_call("take_fds", fd, "", result, (1 + max) * sizeof(int)) ||
        !result[0])
        return done;
    struct cmsghdr *c = m->msg_control;
    c->cmsg_level = SOL_SOCKET;
    c->cmsg_type = SCM_RIGHTS;
    c->cmsg_len = CMSG_LEN(result[0] * sizeof(int));
    memcpy(CMSG_DATA(c), result + 1, result[0] * sizeof(int));
    for (int i = 1; i <= result[0]; i++) {
        new_fd(result[i]);
        if (flags & MSG_CMSG_CLOEXEC)
            set_cloexec(result[i], 1);
    }
    m->msg_controllen = CMSG_SPACE(result[0] * sizeof(int));
    if (m->msg_controllen > space)
        m->msg_controllen = space;
    return done;
}
ssize_t send(int fd, const void *b, size_t n, int flags) {
    struct iovec v = {(void *)b, n};
    return sendmsg(fd, &(struct msghdr){.msg_iov = &v, .msg_iovlen = 1}, flags);
}
ssize_t recv(int fd, void *b, size_t n, int flags) {
    struct iovec v = {b, n};
    return recvmsg(fd, &(struct msghdr){.msg_iov = &v, .msg_iovlen = 1}, flags);
}
ssize_t sendto(int fd, const void *b, size_t n, int flags,
               const struct sockaddr *a, socklen_t size) {
    return a ? fail(EISCONN) : send(fd, b, n, flags);
}
ssize_t recvfrom(int fd, void *b, size_t n, int flags, struct sockaddr *a,
                 socklen_t *size) {
    if (a && size)
        unnamed(fd, a, size);
    return recv(fd, b, n, flags);
}

int h_errno;
const char *hstrerror(int e) { return "No network"; }
const char *gai_strerror(int e) { return "No network"; }
struct hostent *gethostbyname(const char *name) {
    h_errno = NO_RECOVERY;
    return 0;
}
struct hostent *gethostbyaddr(const void *address, socklen_t n, int family) {
    return gethostbyname(NULL);
}
struct servent *getservbyname(const char *name, const char *protocol) {
    return 0;
}
int getaddrinfo(const char *host, const char *service,
                const struct addrinfo *hints, struct addrinfo **out) {
    return EAI_FAIL;
}
void freeaddrinfo(struct addrinfo *a) {}
int getnameinfo(const struct sockaddr *a, socklen_t n, char *host, socklen_t hn,
                char *service, socklen_t sn, int flags) {
    return EAI_FAIL;
}

/* ---- shell commands ---- */
static struct {
    FILE *f;
    int pid;
} popened[8];
FILE *popen(const char *cmd, const char *mode) {
    int w = mode[0] == 'w'; /* the end of the pipe for the caller */
    int p[2], i = 0;
    LOCK();
    while (i < 8 && popened[i].f)
        i++;
    if (i == 8 || pipe(p)) {
        UNLOCK();
        return NULL;
    }
    fflush(NULL);
    pid_t pid = vfork();
    if (!pid) {
        dup2(p[!w], !w);
        __wrap_close(p[0]);
        __wrap_close(p[1]);
        execlp("sh", "sh", "-c", cmd, (char *)NULL);
        __wrap__exit(127);
    }
    __wrap_close(p[!w]);
    set_cloexec(p[w], 1);
    popened[i].pid = pid;
    FILE *f = popened[i].f = fdopen(p[w], w ? "w" : "r");
    UNLOCK();
    return f;
}
int pclose(FILE *f) {
    for (int i = 0; i < 8; i++)
        if (popened[i].f == f) {
            int s = -1;
            popened[i].f = NULL;
            fclose(f);
            waitpid(popened[i].pid, &s, 0);
            return s;
        }
    return fail(ECHILD);
}
int system(const char *cmd) {
    int s = -1;
    if (!cmd)
        return 1;
    fflush(NULL);
    pid_t pid = vfork();
    if (!pid) {
        execlp("sh", "sh", "-c", cmd, (char *)NULL);
        __wrap__exit(127);
    }
    waitpid(pid, &s, 0);
    return s;
}
