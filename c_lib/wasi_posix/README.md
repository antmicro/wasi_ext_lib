# wasi_posix

This library helps to port POSIX programs to [jswasi](https://github.com/antmicro/jswasi).
It implements functions that `wasi-libc` does not have with extended syscalls:

- processes: `fork`, `vfork`, `exec*`, `waitpid`, `popen`, `system`, process groups and sessions
- signals and timers: `sigaction`, `sigprocmask`, `kill`, `alarm`, `setitimer`
- descriptors: `dup`, `dup2`, `pipe`, `fcntl`
- terminals: `tcgetattr`, `tcsetattr`, `tcsetpgrp`, `openpty`, `login_tty`
- Unix sockets of type `SOCK_STREAM`: `socketpair`, `bind`, `connect`, `sendmsg` with descriptors
- framebuffer: `mmap`, `msync` and `ioctl` of `/dev/fb0`
- files and mounts: `mkfifo`, `mkstemp`, `statfs`, `mount`, `getmntent`

## Usage

```
(cd c_lib && make wasi_posix)
clang --target=wasm32-wasip1 --config=c_lib/bin/wasi_posix/wasi_posix.cfg program.c -o program
```

The configuration file contains all flags to compile and link a program.
The `c_lib/bin/wasi_posix` directory can be moved.
Do not add its headers to a common sysroot, because they replace headers of `wasi-libc`.
Do not link `wasi_c_sup` to the same program, because it has functions with the same names.

## fork and threads

The `wasi-posix-cc` script runs clang with the right configuration.
Set `WASI_SDK_PATH` before you use it, and pass the same options when you compile and link:

```
bin=c_lib/bin/wasi_posix
$bin/wasi-posix-cc program.c -o program                  # as above
$bin/wasi-posix-cc --fork program.c -o program           # fork and forkpty
$bin/wasi-posix-cc -pthread program.c -o program         # threads
$bin/wasi-posix-cc --fork -pthread program.c -o program  # both
```

`--fork` needs `wasm-opt` from [Binaryen](https://github.com/WebAssembly/binaryen) (tested with version 134) in `PATH` or `WASM_OPT`.
It saves the WebAssembly stack with Asyncify, so that both processes can return from `fork`.
Functions that can call `fork` get larger and slower: bash is two times larger, and its loops take two times longer.
`fork` fails with `ENOSYS` in signal handlers, before `main`, in functions of `atexit` and in threads other than the main one.

Without `--fork`, `fork` and `forkpty` always fail. Use `vfork` with `exec*`, or `wasi_posix_fork`, which starts the child in the given function:

```c
pid_t wasi_posix_fork(void (*child)(void *), void *arg);
```

Programs with threads have a shared memory with a limit of 1 GiB. Use `-Wl,--max-memory=<bytes>` to change it.

- Any thread can run a signal handler. A thread that waits for another thread, for instance in `pthread_join`, does not run it.
- All threads have the same signal mask.
- `vfork` changes the descriptors of the whole process until `exec*`, so other threads must not use the same descriptors at that time.

## Framebuffer

If the page provides a canvas, programs can draw in `/dev/fb0` with `write` or `mmap`, and use the requests from `linux/fb.h`.
There is one mode, 32 bits per pixel, without a color map.

A mapping needs no changes in the program: its picture gets to the screen when the program calls the kernel, waits, or at the start of its functions, at most once for each refresh of the screen.
`msync`, `FBIOPAN_DISPLAY` and `FBIO_WAITFORVSYNC` copy it immediately.
A process can have one mapping of the framebuffer. It does not see what other processes draw later.

## Differences from POSIX

- A signal handler runs only in a library function that calls the kernel, or at the start of a function of the program.
  To run handlers also in loops without function calls, compile the file with `-fsanitize-coverage=bb,trace-pc`
  instead of the default `func,trace-pc`.
- There is one user, root. Changes of owners, permissions and limits succeed, but have no effect.
- Names of files must be valid UTF-8.
- There is no network. Sockets are only for processes in the same system.
