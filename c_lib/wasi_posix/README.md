# wasi_posix

This library helps to port POSIX programs to [jswasi](https://github.com/antmicro/jswasi).
It implements functions that `wasi-libc` does not have with extended syscalls:

- processes: `vfork`, `exec*`, `waitpid`, `popen`, `system`, process groups and sessions
- signals and timers: `sigaction`, `sigprocmask`, `kill`, `alarm`, `setitimer`
- descriptors: `dup`, `dup2`, `pipe`, `fcntl`
- terminals: `tcgetattr`, `tcsetattr`, `tcsetpgrp`, `openpty`, `login_tty`
- Unix sockets of type `SOCK_STREAM`: `socketpair`, `bind`, `connect`, `sendmsg` with descriptors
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

## Differences from POSIX

- `fork` and `forkpty` always fail. Use `vfork` with `exec*`, or `wasi_posix_fork`, which starts the child in the given function:
  ```c
  pid_t wasi_posix_fork(void (*child)(void *), void *arg);
  ```
  It needs a kernel with the `fork` extended syscall.
- A signal handler runs only in a library function that calls the kernel, or at the start of a function of the program.
  To run handlers also in loops without function calls, compile the file with `-fsanitize-coverage=bb,trace-pc`
  instead of the default `func,trace-pc`.
- There is one user, root. Changes of owners, permissions and limits succeed, but have no effect.
- Names of files must be valid UTF-8.
- There is no network and no support for threads. Sockets are only for processes in the same system.
