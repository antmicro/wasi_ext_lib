# wasi_posix

This library helps to port POSIX programs to [jswasi](https://github.com/antmicro/jswasi).
It implements functions that `wasi-libc` does not have with extended syscalls:

- processes: `fork`, `vfork`, `exec*`, `waitpid`, `popen`, `system`, process groups and sessions
- signals and timers: `sigaction`, `sigprocmask`, `kill`, `alarm`, `setitimer`
- descriptors: `dup`, `dup2`, `pipe`, `fcntl`
- terminals: `tcgetattr`, `tcsetattr`, `tcsetpgrp`, `openpty`, `login_tty`
- Unix sockets of type `SOCK_STREAM` and `SOCK_SEQPACKET`: `socketpair`, `bind`, `connect`, `sendmsg` with descriptors
- messages and version of the kernel: `klogctl`, `uname`, `gethostname` (from `/etc/hostname`)
- shared memory: `shmget`, `shmat`, `shmdt`, `shmctl`
- framebuffer: `mmap`, `msync` and `ioctl` of `/dev/fb0`
- keyboard and mouse: `/dev/input/event*`, `/dev/input/mice` and the Linux console in raw mode
- `select` with the `fd_set` of Linux
- files and mounts: `mkfifo`, `mkstemp`, `statfs`, `mount`, `getmntent`, `inotify_init1`
- times: `CLOCK_THREAD_CPUTIME_ID`, `getloadavg`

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

## Shared libraries

`make wasi_posix_dynamic` also makes `bin/wasi_posix/ld-jswasi.so`, which has the C and C++ library and the dynamic linker. It needs `wasm-opt` and Python 3.
Put this file in `/usr/lib` of the root filesystem, and libraries in `/lib`, `/usr/lib`, `/usr/local/lib` or a directory of `LD_LIBRARY_PATH`.

```sh
$bin/wasi-posix-cc --dynamic -shared one.c -o libone.so
$bin/wasi-posix-cc --dynamic program.c libone.so -o program
```

For C++, add `--driver-mode=g++ -fwasm-exceptions`. Exceptions can go from one library to another.
Programs can open more libraries with `dlopen`. Running threads get them also.

- Compile all objects with `--dynamic`. All files of a program have to be made with the same version of wasi-sdk.
- These programs always have threads.
- `fork` needs `--dynamic --fork` for the program and for each library that has a function on the stack when the program calls `fork`. Other libraries do not need it. If a function on the stack does not support it, for instance `qsort`, `fork` fails with `ENOSYS`. `vfork` and `wasi_posix_fork` always work.
- A library can not use a thread-local variable of a different library.
- `dlclose` removes a library if no other library uses it and no thread has C++ objects with a destructor of it. Other threads release it at their next call of the kernel.
- `RTLD_LOCAL` and `RTLD_NEXT` have no special effect.
- The name of a library is its file name, `-soname` is ignored.
- If there is no `libone.so.1`, `dlopen` looks for `libone.so`. `libc.so.6` is the library in `ld-jswasi.so`.
- A thread loads the libraries of other threads when it calls a function or the kernel. A loop without calls must not wait for a pointer to a function of a new library.

## Framebuffer

If the page provides a canvas, programs can draw in `/dev/fb0` with `write` or `mmap`, and use the requests from `linux/fb.h`.
Programs can set the resolution, up to the size of the canvas, 8 bits per pixel with a color map, 16 or 32 bits per pixel, and a virtual height of two screens.

A mapping needs no changes in the program: its picture gets to the screen when the program calls the kernel, waits, or at the start of its functions, at most once for each refresh of the screen.
Pictures of other programs get to the mapping at the same time.
`msync`, `FBIOPAN_DISPLAY` and `FBIO_WAITFORVSYNC` copy it immediately.
All mappings in a process share one buffer. After a change to a bigger mode, unmap all of them before the next `mmap`.

## Shared memory

A segment that a program attaches is a copy in its own memory.
Other processes get its changes when the program writes to a descriptor, sends a signal, starts a process or ends.
The program gets changes of others after each call of the kernel.

- Processes can use pipes, sockets or signals to take turns, like X11 programs with MIT-SHM. Locks in the segment do not work.
- The kernel selects the address, so the second argument of `shmat` must be `NULL`.
- Only the thread that attached a segment can exchange changes and detach it.

## Keyboard and mouse

If the page provides an element for input, there are:

- `/dev/input/event0` (keyboard) and `/dev/input/event1` (mouse), with the requests from `linux/input.h`
- `/dev/input/mice`, a PS/2 mouse, also with the wheel
- `/dev/tty0` and `/dev/tty1`: the Linux console with the requests from `linux/kd.h` and `linux/vt.h`. It gives characters or, in raw modes, codes of keys. Its text is on the framebuffer.

The time of an event is from `CLOCK_REALTIME`.

## Differences from POSIX

- A signal handler runs only in a library function that calls the kernel, or at the start of a function of the program.
  To run handlers also in loops without function calls, compile the file with `-fsanitize-coverage=bb,trace-pc`
  instead of the default `func,trace-pc`.
- There is one user, root. Changes of owners, permissions and limits succeed, but have no effect.
- Names of files must be valid UTF-8.
- There is no network. Sockets are only for processes in the same system.
