# The FeatherOS C Library and Its POSIX Subset

FeatherOS has its own C library, written from scratch under `src/libc/` and linked statically into every program. This page lists what it provides, where it differs from ISO C and POSIX, and what is left out on purpose. Error numbers, `open` flags, `waitpid` statuses and the `reboot` commands use Linux's values, so code and documentation written for Linux read the same here.

The headers are plain C, and C++ sees the same functions with C linkage. The implementation is freestanding C++ in `FeatherOS::LibC`. It uses only the compiler's own `stdint.h`, `stddef.h`, `stdarg.h`, `stdbool.h` and `float.h`, plus a `limits.h` that adds `LLONG_MAX` and similar to the compiler's.

## Writing a program

```cpp
#include <stdio.h>

int main(int argc, char** argv)
{
    printf("hello from %s\n", argv[0]);
    return 0;
}
```

Save it as `src/user/<name>.cpp` and add `<name>:<name>` to `FEATHEROS_PROGRAMS` in `src/user/CMakeLists.txt`. The build places it in `/system` as `/system/<name>` and in the test disk's root as `/bin/<name>` (`/sbin/<name>` for `init`, `mount`, `umount`, `sync`, `net` and `dhcp`), where the shell finds it by name. A copy anywhere else runs too, by its path (`/tmp/tool`, `./tool`) or by name from a directory in `PATH`, which is `/bin:/sbin:/system`. Every program in `src/user/` is written this way, except `test_program`, a kernel self-test that defines `_start` itself.

**Startup.** The C library's `_start` does four things before `main`:
- copies the arguments to writable memory, since the kernel maps them read-only
- loads the environment
- runs `.preinit_array` and `.init_array`, which include C++ static constructors and `__attribute__((constructor))` functions
- calls `exit(main(argc, argv))`

`argv[0]` is the path the program was started with, or its name for a program in `/system`. The test disk's root also holds every program in `/bin`, which `PATH` lists first, so the shell runs those, with `argv[0]` set to `/bin/<name>`.

**Exit.** `exit` runs `atexit` handlers and C++ static destructors, newest first. It then runs `.fini_array`, flushes the stdio streams, and passes the low 8 bits of the status to the kernel. `abort` raises `SIGABRT`, so a handler runs first, and ends the program with it even if the handler returns.

**Threads.** The library is thread-safe where POSIX requires it. Its own locks (`src/libc/lock.cpp`) sleep in the kernel only while contended.
- `errno` is per thread, through TLS behind `__errno_location()`.
- `malloc`, `calloc`, `realloc` and `free` share one lock.
- Every stdio function locks its stream for the whole call, so a `printf` line from one thread never mixes with another's; `flockfile` holds the lock across calls. Opening, closing and `fflush(NULL)` also take a lock over the list of streams. At `exit`, a stream another thread holds is not flushed, since that thread may be blocked reading for good.
- `atexit` and `__cxa_atexit` registration is locked, and a function-local static's initializer runs once while other threads wait (`__cxa_guard_*`).
- `__cxa_thread_atexit` runs `thread_local` destructors in their own thread, newest first, when it ends; `exit` runs the calling thread's before the `atexit` handlers.
- Not thread-safe, as POSIX allows: `strtok` (use `strtok_r`), `rand`, `getenv` against `setenv`/`putenv`, and the time functions that return a static buffer (`gmtime`, `asctime`, `ctime`; use the `_r` forms). A signal handler must not call stdio or `malloc`.

## Limits that shape the API

These come from the kernel and apply everywhere below.

| Limit | Value |
| --- | --- |
| Command line passed to a program | 1023 characters, at most 16 words including the name |
| Environment | 1 KiB and at most 32 variables |
| Path | 1023 characters (`PATH_MAX` 1024 with the terminator), each name at most 255 (`NAME_MAX`) |
| Symbolic links | 40 followed per path, then `ELOOP` |
| Open files per process | 256 descriptors (`RLIMIT_NOFILE`'s soft limit, which `setrlimit` raises to 1024), the console's 0, 1 and 2 included |
| Open files system-wide | 1024 distinct disk, `/tmp` and `/etc` files (`ENFILE` past that); any number of descriptors share one |
| Running children per process | 16 |
| Memory per process | 16384 pages (64 MiB), including the image and stack |
| Clocks | the wall clock counts whole seconds; the monotonic clock counts nanoseconds, finer than a tick where the CPU has a trusted counter |

## The file system

`/` is the FAT16 disk. These are mounted on top of it:

| Path | Contents |
| --- | --- |
| `/system` | The read-only initramfs, which holds every bundled program as `/system/<name>` |
| `/dev` | `null`, `zero` and `random`, as on Linux; all take writes. `tty` opens the caller's controlling terminal, or fails with `ENXIO` without one |
| `/tmp` | A RAM filesystem, emptied on restart: at most 128 entries and 4 MiB, with case-sensitive names |
| `/proc` | Read-only: `meminfo` (with `Cached`, the page cache's size), `stat` (uptime and CPU use), `diskstats` (one line per disk, `name sector_bytes read_sectors written_sectors`), `netstat` (one line per interface, `eth0` only: `name up rx_bytes rx_packets tx_bytes tx_packets rx_dropped`; not Linux's formats), `mounts`, and `<pid>/status` for each process; `/proc/self` is the caller |

`/proc/mounts` lists every mount as Linux does, `<source> <point> <type> <ro|rw> 0 0`, in mount order, and `mount` and `umount` (`sys/mount.h`) change them. `/bin`, an ordinary disk directory, is the second entry of the default `PATH`, for programs copied to the disk. Disk names ignore case and are at most 63 ASCII characters (FAT16's limit; ext2 and `/tmp` take 255 bytes), and no file can have holes. Symbolic links are followed anywhere in a path and across mounts, and `..` after one leads to the parent of its target, as POSIX's physical walk does; `/tmp`, `/etc` and ext2 hold them, FAT16 does not. `/proc` files follow Linux's `Name:\tvalue` layout, but with fewer fields.

## Headers

### `string.h`

Provides:
- the memory functions: `memcpy`, `memmove`, `memset`, `memcmp`, `memchr`
- the string functions: `strlen`, `strnlen`, `strcpy`, `strncpy`, `strcat`, `strncat`, `strcmp`, `strncmp`, `strchr`, `strrchr`, `strstr`, `strspn`, `strcspn`, `strpbrk`, `strtok`, `strtok_r`
- the allocating copies `strdup` and `strndup`
- `strerror`

There is no locale, so `strcoll` and `strxfrm` are left out. `strerror` knows a message for every value in `errno.h`.

### `ctype.h`

The `is*` classifiers, `tolower` and `toupper`, for ASCII only, since `"C"` is the only locale.

### `limits.h`

The compiler's own limits, plus `LLONG_MIN`, `LLONG_MAX` and `ULLONG_MAX` where it leaves them out, and the kernel's: `PATH_MAX` 1024 (a path with its terminator, the size of the kernel's path buffers), `NAME_MAX` 255 (one component, as `d_name` holds it with its terminator), `PIPE_BUF` 512 (there is no `OPEN_MAX`, as in glibc: ask `sysconf(_SC_OPEN_MAX)`), and the C library's `PTHREAD_KEYS_MAX` 128 and `PTHREAD_DESTRUCTOR_ITERATIONS` 4. FAT16 names stay at most 63 ASCII characters within `NAME_MAX`.

### `errno.h`

`errno`, with these error numbers, at Linux's values:

`EPERM ENOENT ESRCH EINTR EIO ENXIO E2BIG ENOEXEC EBADF ECHILD EAGAIN/EWOULDBLOCK ENOMEM EFAULT EBUSY EEXIST EXDEV ENODEV ENOTDIR EISDIR EINVAL ENFILE EMFILE ENOTTY EFBIG ENOSPC ESPIPE EROFS EMLINK EPIPE EDOM ERANGE EDEADLK ENAMETOOLONG ENOSYS ENOTEMPTY ELOOP EOVERFLOW EILSEQ ENOTSOCK EDESTADDRREQ EMSGSIZE ENOPROTOOPT EPROTONOSUPPORT EOPNOTSUPP/ENOTSUP EAFNOSUPPORT EADDRINUSE EADDRNOTAVAIL ENETDOWN ENETUNREACH ECONNRESET ENOBUFS EISCONN ENOTCONN ETIMEDOUT ECONNREFUSED EHOSTUNREACH EALREADY EINPROGRESS ESHUTDOWN` (`ESHUTDOWN`, as Linux's 108, is what `posix_spawn` returns once a shutdown has begun)

Each kernel error maps to one of them. A path of `PATH_MAX` characters or more, as passed, once joined to the working directory or once its symbolic links are expanded (a link's target and the rest of the path still to walk must fit together, too), or with a component over `NAME_MAX`, fails with `ENAMETOOLONG`. More than 40 links on the way, or `O_NOFOLLOW` on a link, fail with `ELOOP`. A background read of the controlling terminal that ignores or blocks `SIGTTIN`, or comes from an orphaned group, fails with `EIO`, as on Linux.

### `stdlib.h`

- **Process:** `exit`, `_Exit`, `abort` and `atexit`. `atexit` and `__cxa_atexit` share one list of 32 handlers.
- **Memory:** `malloc`, `calloc`, `realloc`, `free` and `posix_memalign`, plus glibc's `malloc_usable_size` in `malloc.h`, which full Swift's `ManagedBuffer.capacity` reads.
  - Blocks are 16-byte aligned and come from a first-fit allocator with address-ordered free lists.
  - `posix_memalign` takes any power-of-two alignment: a larger one over-allocates and frees the bytes before the aligned block. `realloc` keeps only 16-byte alignment when it moves a block.
  - The heap grows in 64 KiB steps. Freed memory is reused, and once more than 256 KiB is free at the end of the heap, all but 64 KiB of it goes back to the kernel. Free space below blocks still in use stays, since only the end of the heap can move.
  - Freeing a pointer that `malloc` did not return, or freeing one twice, aborts.
- **Randomness:** `arc4random_buf` fills a buffer from `/dev/random`, read 256 bytes at a time. It is only as random as the kernel's source (hardware randomness when the CPU has it, otherwise the cycle counter), so it is not cryptographic everywhere, and it aborts if the device cannot be opened. Swift's hashing and random numbers use it. `arc4random` and `arc4random_uniform` are not provided.
- **Numbers:**
  - `abs`, `labs`, `llabs`, `div`, `ldiv` and `lldiv`.
  - `atoi`, `atol`, `atoll`, `strtol`, `strtoll`, `strtoul` and `strtoull`, with bases 0 and 2–36.
  - `strtod`, `strtof`, `strtold` and `atof`. These are correctly rounded (ties to even), and accept hexadecimal floats, `inf`, `infinity` and `nan(...)`.
- **Sorting:** `qsort`, a heapsort, so it never needs extra memory but is not stable. `bsearch`.
- **Paths:** `realpath` asks the kernel's walk for the physical path of an existing file, with every symbolic link, `.`, `..` and repeated `/` resolved; with a null buffer it returns one from `malloc` of `PATH_MAX` bytes. An empty path fails with `ENOENT`.
- **Environment:** `getenv`, `setenv` and `unsetenv`. `putenv` is left out, because the table keeps its own copies of the strings.
- **Random numbers:** `rand` and `srand`, a 64-bit linear congruential generator.
- **Pseudo-terminals:** `posix_openpt`, `grantpt`, `unlockpt`, `ptsname` and `ptsname_r`. `posix_openpt` takes `O_RDWR`, optionally with `O_NOCTTY` and `O_CLOEXEC`, and opens `/dev/ptmx`; there are 16 pairs, after which it fails with `ENXIO`. The slave is `/dev/pts/N`, and opening it fails with `EIO` until `unlockpt`. There are no owners or permissions, so `grantpt` only checks that the descriptor is a master. `isatty` is false for a master and true for a slave. `ptsname` returns a static buffer. Closing the master hangs up the slave: the session it was the controlling terminal of loses it and every process there gets `SIGHUP`, reads on the slave return 0, writes fail with `EIO`, and `poll` reports `POLLHUP`. Once every slave descriptor is closed, reads on the master return the rest of the output and then 0 (end of file, as on macOS and the BSDs, where Linux returns `EIO`), with `POLLHUP`. A process's `tcsetattr` settings are restored on every terminal when it exits.

Not provided:
- `system`, because there is no `/bin/sh -c`
- `mkstemp`, `mbtowc` and the other multibyte functions but `uchar.h`'s

### `inttypes.h`

The `PRI*` and `SCN*` format macros for every width, `least`, `fast`, `max` and `ptr` type, and `imaxabs`, `imaxdiv`, `strtoimax` and `strtoumax`. The 64-bit types and `intptr_t` are `long` on both targets. GCC makes the fast 8- and 16-bit types `int`, while Clang makes them `char` and `short`, so their `SCN` macros follow the compiler.

### `uchar.h`

`mbstate_t`, `mbrtoc16`, `c16rtomb`, `mbrtoc32` and `c32rtomb`. Multibyte text is always UTF-8.
- **Decoding:** a character may arrive over several calls, which return `(size_t)-2` until it is complete.
- **Errors:** overlong forms, surrogates, values past U+10FFFF and stray continuation bytes fail with `EILSEQ`.
- **Surrogate pairs:** `mbrtoc16` returns a character past U+FFFF as a pair, the low half from the next call as `(size_t)-3`. `c16rtomb` writes nothing for a high surrogate, and the whole character for the low one that follows.

FeatherOS's `<cuchar>` and `<string>` take `mbstate_t` from here.

### `stdio.h`

**Streams.** `stdin`, `stdout` and `stderr` are the console. `stdout` is line-buffered and `stderr` unbuffered. Reading the console flushes `stdout` first, so a prompt without a newline still appears.

- **Opening:** `fopen` takes `"r"`, `"w"` and `"a"`, each optionally with `+`; a `b` is ignored. A disk file can have only one writer at a time, so a second open for writing fails with `EBUSY`. `fdopen` is also provided.
- **Buffers and errors:** `fclose`, `fflush`, `setvbuf` and `setbuf`. `setvbuf` uses only the mode: every stream keeps its own 512-byte buffer. `feof`, `ferror`, `clearerr` and `fileno` are also provided.
- **Reading and writing:** `fread`, `fwrite`, `fgetc`, `getc`, `getchar`, `ungetc`, `fgets`, `getline`, `fputc`, `putc`, `putchar`, `fputs` and `puts`.
- **Seeking:** `fseek`, `ftell` and `rewind`. Offsets past the end of a file fail with `EINVAL`, and the console cannot seek (`ESPIPE`).
- **Files:** `remove`, `rename` and `perror`. `rename` works within one filesystem only (`EXDEV` between the disk and `/tmp`). An existing target of the same kind is replaced by the one filesystem call: a file or link by a file or link, a directory by a directory that is empty (`ENOTEMPTY` otherwise); a file onto a directory is `EISDIR` and a directory onto a file `ENOTDIR`, and a name onto itself or onto another hard link of the same file changes nothing. The replacement is atomic on ext2, ext3, ext4 and `/tmp`: after a crash the target is the old file or the new one (ext2 without a journal may leak the old inode until `e2fsck -fy`). On FAT16 it is not: a crash never loses the source, and the target's name keeps its old data or takes the new, but the old target's clusters can leak and the source's clusters can sit under two names until `fsck.fat` runs. A refused or failed rename leaves the target as it was. An open file, as source or as target, gives `EBUSY`. As on Linux, a last component of `.` or `..` in either name fails with `EBUSY`. A mount point, or a directory with a mount point anywhere inside it, also gives `EBUSY`: Linux moves the mount along with a directory that merely contains one, but this mount table matches path text and cannot.

**Formatting.** The family is `printf`, `fprintf`, `dprintf`, `sprintf` and `snprintf`, plus their `v` forms. It supports:
- every flag, width and precision (including `*`)
- the length modifiers `hh h l ll j z t L`
- the conversions `d i u o x X c s p %`, and `f F e E g G a A`

Floating-point output is exact: it is computed with big integers, and matches glibc digit for digit. Positional arguments (`%1$d`), `%n` and wide characters (`%lc`, `%ls`) are not supported; `%n` is printed as written.

**Scanning.** `scanf`, `fscanf` and `sscanf`, plus their `v` forms, read:
- integers, with the same length modifiers as `printf`
- floating-point numbers, through the same parser as `strtod`
- `%c`, `%s`, scansets (`%[...]`), `%n`, `%%`, assignment suppression (`%*d`) and field widths

Not provided:
- `tmpfile`, `tmpnam`, `popen` and `freopen`
- the wide-character functions

Use `remove` and `fopen` in place of the file functions.

### `assert.h`

`assert` prints `Assertion `expr' failed.` with the file, line and function, then calls `abort`. Defining `NDEBUG` turns it off.

### `setjmp.h`

`setjmp` and `longjmp`, in assembly for each architecture:
- **x86-64:** saves the callee-saved general registers, the stack pointer and the return address.
- **AArch64:** saves the same, plus `d8`–`d15`, the callee-saved vector registers.

There are no signals, so `sigsetjmp` and `siglongjmp` are not provided.

### `math.h`

Every function exists for `double` and, with an `f` suffix, `float`, except `frexp`, `ldexp`, `scalbn` and `modf`, which are `double` only (`<cmath>`'s `float` overloads go through them):
- **Exact, bit for bit the same as glibc:** `fabs copysign floor ceil trunc round rint nearbyint fmod remainder frexp ldexp scalbn modf fmin fmax sqrt fma`
- **Within 1–3 units in the last place of glibc:** `exp exp2 log log2 log10 pow sin cos tan asin acos atan atan2 sinh cosh tanh hypot`

Also provided:
- the classification macros: `fpclassify isnan isinf isfinite isnormal signbit`
- `HUGE_VAL`, `INFINITY` and `NAN`
- the common `M_*` constants

`fma` and `fmaf` round `x * y + z` once. They work on the exact product in 128-bit integers, so they need no fused multiply-add instruction. `fmaf` rounds straight to `float`, since going through `double` would round twice.

On x86-64, the `long double` (x87 80-bit) functions `fabsl copysignl floorl ceill truncl roundl rintl nearbyintl fmodl remainderl sqrtl fmal expl exp2l logl log2l log10l sinl cosl` are provided too (`src/libc/arch/x86_64/long_double.cpp`), the ones full Swift's `Float80` calls. Most use x87 instructions: `frndint` under a changed rounding mode, `fprem`/`fprem1`, `fsqrt`, `f2xm1` with `fscale`, and `fyl2x`. `fmal` adds the exact 128-bit product to the addend in 256-bit integers. `sinl` and `cosl` reduce by a three-part π/2 and sum Taylor series, since QEMU computes `fsin` and `fcos` only in double precision. All but the exponentials, logarithms, `sinl` and `cosl` are exact; those are within a few units in the last place.

Errors set `errno` (`math_errhandling` is `MATH_ERRNO`):
- `EDOM` outside a function's domain
- `ERANGE` on overflow, underflow or a pole

Differences:
- `sin`, `cos` and `tan` reduce their argument with a three-part π/2, so they lose precision above about 10^6.
- `rint` and `nearbyint` always round to nearest, ties to even, since there is no `fesetround`; the x87 `rintl` follows the x87 unit's rounding mode, which is to nearest unless a program changes it.
- `sinl` and `cosl` reduce arguments beyond 2^30 modulo the rounded 2π first, so they lose precision there. AArch64 has no `long double` functions.
- `fma` sets `ERANGE` only on overflow, not when the result underflows.
- AArch64 programs cannot do `long double` arithmetic, because the compiler runtime routines for 128-bit floats are missing. They can still print, parse and copy `long double` values. Of libgcc's integer routines, the C library has `__lshrti3` (`src/libc/compiler_runtime.cpp`), which AArch64 code at `-O2` calls to shift `unsigned __int128` values, and the 128-bit divisions `__udivti3`, `__umodti3`, `__divti3` and `__modti3`, which C's `__int128` and Swift's `Int128` and `UInt128` divide through (long division in `src/libc/wide_division.cpp`, host-tested; division by zero traps).
- `fenv.h`, `lround`, `nextafter`, `erf`, `lgamma` and other less common functions are not provided.

### `time.h`

There are no time zones: every time is UTC.

- **Clocks:** `time`, `clock_gettime` with `CLOCK_REALTIME` (10 ms timer ticks, in nanoseconds) and `CLOCK_MONOTONIC` (nanoseconds since boot: the timer tick plus the CPU's fine counter, so it resolves far below the 10 ms tick, and agrees with the tick-based uptime to within 10 ms; an x86-64 CPU without an invariant TSC outside a hypervisor has tick resolution), `clock_getres`, which gives 10 ms for `CLOCK_REALTIME` and 1 ns for `CLOCK_MONOTONIC` (the unit, not a guarantee on that CPU), and `clock_settime` for `CLOCK_REALTIME`, which any process may call.
- **Conversions:**
  - `gmtime` and `gmtime_r`; `localtime` and `localtime_r` return the same as gmtime.
  - `mktime` and `timegm`, which normalize out-of-range fields.
  - `asctime` and `ctime`.
  - `strftime` with every C99 conversion, in the C locale.
- **Sleeping:** `nanosleep`, in whole milliseconds (the kernel sleeps whole timer ticks, so the library finishes the remainder against `CLOCK_MONOTONIC`; `usleep`, `poll` timeouts and `pthread_cond_timedwait` do the same); a signal cuts it short with `EINTR` and the time left in `remaining`.

Differences:
- Dates before 1970 fail with `EOVERFLOW`.
- `clock`, `difftime`, `timer_create` and `CLOCK_PROCESS_CPUTIME_ID` are not provided.

### `unistd.h`, `fcntl.h`, `sys/stat.h`, `sys/types.h`

- **Descriptors:**
  - `read`, `write`, `close` and `lseek`.
  - A `close` of the last descriptor of a pipe end, a socket or a pty master that another thread is blocked on (`read`, `write`, `recv`, `send`, `accept`, `connect`) wakes that thread: the call fails with `EBADF` (Linux leaves it blocked; POSIX does not say), unless it could complete, or a signal (`EINTR`) or a timeout (`EAGAIN`) came first; a `write` that made progress returns its count. The object itself closes when that call returns, so the other end sees end of file, `EPIPE` or FIN only then. Closing one of several descriptors of the open file (`dup`, `fork`) changes nothing. A blocked `/dev/fb0` or `/dev/mouse` read is not woken by `close`.
  - `open` and `creat`, with `O_RDONLY O_WRONLY O_RDWR O_CREAT O_EXCL O_TRUNC O_APPEND O_CLOEXEC O_NONBLOCK O_NOCTTY O_NOFOLLOW`. The lowest free descriptor below the soft `RLIMIT_NOFILE` limit is used (`EMFILE` when none is free, `ENFILE` when a new file would be the 1025th tracked system-wide). A session leader without a controlling terminal takes the first terminal it opens unless it passes `O_NOCTTY`. A symbolic link in the last component is followed, and `O_CREAT` through a dangling one creates its target, as on Linux; `O_NOFOLLOW` makes it fail with `ELOOP` instead (its value is Linux's generic `0400000`, which is Linux's on x86-64 but not on AArch64, where FeatherOS uses the same value). `O_CREAT | O_EXCL` fails with `EEXIST` on any existing name, a link too, a dangling one and with `O_NOFOLLOW` included, decided by the kernel under the volume's lock (no `lstat` first, so no race); `O_EXCL` without `O_CREAT` does nothing. `O_CREAT` takes a mode argument: the new file gets its permission bits (`07777` are read) less the file mask, of which only `0777` are kept, so a set-user-ID or set-group-ID bit is dropped. `open` without `O_CREAT` reads no mode. An existing file keeps its mode. FAT16 and, until the virtual filesystems store modes, tmpfs take the call and report their fixed modes as before. `fopen` and the shell's redirections create with `0666` less the mask.
  - `openat` does what `open` does for an absolute path, or a relative one with `AT_FDCWD`. Directories cannot be opened, so a relative path with any other descriptor fails with `ENOTDIR`, or `EBADF` when the descriptor is not open. `readlinkat`, `symlinkat` and `linkat` follow the same rule; `linkat` takes `AT_SYMLINK_FOLLOW` (it follows `from` through `realpath`), and `fcntl.h` defines `AT_SYMLINK_NOFOLLOW` too, though no function takes it yet.
  - `dup` and `dup2` share the open file, its offset and its `O_APPEND` and `O_NONBLOCK` flags. `fcntl` supports `F_DUPFD`, `F_DUPFD_CLOEXEC`, `F_GETFD` and `F_SETFD` (`FD_CLOEXEC`), and `F_GETFL` and `F_SETFL`, which reports the access mode and changes `O_APPEND` and `O_NONBLOCK`, ignoring other flags as Linux does. Locks are not provided.
  - `O_NONBLOCK` makes a pipe or socket call that would wait fail with `EAGAIN` instead; on files it changes nothing. A terminal's flags cannot change (`EINVAL`), since every process shares the console's open file; raw mode with `VMIN` 0 reads it without waiting.
  - Programs started with `posix_spawn` inherit every descriptor not marked close-on-exec.
  - `pipe` and `pipe2` (with `O_CLOEXEC` and `O_NONBLOCK`) make a 4 KiB pipe. `PIPE_BUF` is 512: writes up to that size are never split. Reading returns 0 once every write end is closed; writing with no read end left raises `SIGPIPE` and fails with `EPIPE`. A non-blocking write writes the 512-byte pieces that fit, and fails with `EAGAIN` when not even the first does. `fstat` reports `S_IFIFO`, and seeking fails with `ESPIPE`.
  - With `O_APPEND`, every write goes to the end, as POSIX requires.
  - `O_CREAT` and `O_TRUNC` need write access.
  - Offsets past the end of a file fail with `EINVAL`, because files cannot have holes.
- **Files and directories:** `unlink`, `rmdir`, `mkdir`, `chmod`, `chown`, `lchown`, `umask`, `chdir`, `getcwd`, `stat`, `lstat`, `fstat`, `access`, `isatty`, `readlink`, `symlink` and `link`.
  - Owners and permission bits are stored and shown but not enforced yet (`docs/plans/rights.md`).
  - `struct stat` has every POSIX field: `st_dev` (a number per mount), `st_ino`, `st_mode`, `st_nlink`, `st_uid`, `st_gid`, `st_rdev` (always 0), `st_size`, `st_blksize` (512), `st_blocks` (512-byte units of the size), and `st_atim`, `st_mtim` and `st_ctim` as `struct timespec`, with `st_atime`, `st_mtime` and `st_ctime` as macros for their seconds. The type macros are `S_ISREG`, `S_ISDIR`, `S_ISLNK`, `S_ISCHR`, `S_ISBLK`, `S_ISFIFO` and `S_ISSOCK`, with the `S_IF*` bits and the permission constants (`S_IRWXU` … `S_IXOTH`, `S_ISUID`, `S_ISGID`, `S_ISVTX`) at Linux's values.
  - What `stat` reports comes from the filesystem: ext2 has real modes, owners, link counts and times, with nanoseconds where its inodes are large enough; FAT16 reports `0644` or `0755` (`0444` or `0555` read-only), one link, owner 0 and times of 0, since its timestamps are not read yet; the initramfs and `/proc` `0444` and `0555`, `/tmp` and `/etc` `0644` and `0755`, `/dev` `S_IFCHR` `0666`, all with times of 0.
  - `stat`, `chdir`, `opendir` and `access` follow a symbolic link in the last component; `lstat` describes the link itself (`S_IFLNK`, its target's length as `st_size`), and `unlink`, `rmdir`, `mkdir`, `rename`, `readlink`, `symlink` and `link` act on it, as on Linux. `chdir` through a link stores the target's physical path, so `getcwd` never shows a link, and `cd link/..` leads to the target's parent. An ext2 device node, FIFO or socket has no type bits in `st_mode`, since the shared filesystem core does not say which it is.
  - `readlink` copies the target without a terminator, cut to the buffer, and fails with `EINVAL` for anything but a link. `symlink` stores its target as given, which need not exist (an empty one fails with `ENOENT`); `link` follows neither name. Both fail with `EEXIST`, then `ENOENT` for a missing parent, then (`link` only) `EXDEV` across filesystems, then `EROFS` on a read-only filesystem, then `EPERM` where the filesystem holds no such links, as Linux's vfat answers: FAT16 holds neither kind, `/tmp` and `/etc` only symbolic links, and ext2 both (on a read-write mount). `link` on a directory is `EPERM`, and past ext2's 32000 links `EMLINK`.
  - `fstat` on a pipe reports `S_IFIFO` `0600`, on a socket `S_IFSOCK` `0777`, and on a terminal `S_IFCHR` `0620`, each with device 0 and a node number of its own.
  - `access` takes `F_OK` or any of `R_OK`, `W_OK` and `X_OK` (`EINVAL` for another bit) and judges by the real user and group ids and the supplementary groups, not the effective ones of a setuid program, by the same rules as `open`: search on every directory of the path (`EACCES`), then the mode bits of the file's class, uid 0 passing all of them. `W_OK` fails with `EROFS` for anything on a read-only filesystem (the initramfs, `/proc`, a mount made with `MS_RDONLY`). `X_OK` on a file of a `noexec` mount fails with `EACCES` for every caller, after the mode; a directory there keeps its search right. On a FAT16 volume, which stores no execute bit, `X_OK` on a file passes unless the mount is `noexec`.
  - `isatty` is true for terminals (the console, `/dev/tty` and pseudo-terminal slaves), not for the other devices in `/dev`, which are also `S_IFCHR`.
  - `mkdir` stores its mode (cut to `0777`, less the file mask) on ext2, ext3 and ext4; `mkdir(path, 01777)` under the default mask gives `0755`. The file mask starts at `022` and `umask(mask)` sets it to `mask & 0777` and returns the previous one; a spawned program inherits it (`posix_spawnattr_setcredentials_np` gives a child another). `posix_spawn_file_actions_addopen` keeps its mode and passes it to the `open` it runs in the caller, so the caller's mask applies, not the child's.
  - `chmod(path, mode)` follows a symbolic link and sets the permission bits `07777` of `mode` (type bits are ignored, as on Linux). `EPERM` for a caller that is neither the owner nor uid 0, for a set-group-ID bit on a file whose group the caller is not in, and on FAT16, tmpfs and devices; `EBUSY` when a set-ID bit is added to a file open for writing; `EROFS` on a read-only mount (`/system`, `/proc`, `-o ro`); a set-ID bit on a directory or special file is dropped without an error. `chown(path, user, group)` follows a link, `lchown` changes the link itself; an id of `(uid_t)-1` or `(gid_t)-1` keeps that half. Only uid 0 may change the owner, the owner may set the group to one it is in, others get `EPERM`; a change of owner or group clears the set-ID bits of a regular file, also when it names the present ids, and naming none changes nothing. `fchmod`, `fchown`, `fchmodat` and `fchownat` are not provided; `chmod` and `chown` on the path do the job.
  - `rmdir` of a path whose last component is `.` fails with `EINVAL` and of one ending in `..` with `ENOTEMPTY`, as on Linux.
  - Failures inside a disk filesystem keep their reason: a full volume gives `ENOSPC` (a `write` that fills it returns the bytes that fit, the next one fails), too many links or subdirectories `EMLINK`, a file past the filesystem's size limit `EFBIG`, a damaged volume `EIO`.
- **`statvfs`** (`sys/statvfs.h`; `fsblkcnt_t` and `fsfilcnt_t` in `sys/types.h`): resolves the path with `realpath` (its errors apply), reads `/proc/fsstat` and uses the line of the longest mount point that is the path or a parent of it, by whole components. `f_bsize` and `f_frsize` are the volume's block size (a cluster for FAT16), `f_bfree` its free blocks and `f_bavail` the same number (ext's reserved blocks are not subtracted), `f_files` and `f_ffree` its inodes (0 for FAT16), `f_namemax` is 255, `f_fsid` 0, and `ST_RDONLY` is the only `f_flag`. `/system`, `/dev` and `/proc` have no counts and report 0 blocks and files; `/tmp`, `/etc` and the RAM mount report tmpfs's one 4 MiB limit in 4096-byte blocks and 128 entries, shared by the three. `EIO` if `/proc/fsstat` cannot be read or lists no mount for the path. `fstatvfs` and `statfs` are not provided.
- **`sync`** syncs every mounted filesystem before it returns (Linux's behaviour; POSIX only asks that the writes be scheduled), so an ext2 volume is clean afterwards until the next change. On ext3 and ext4 it commits the journal's running transaction without checkpointing, as on Linux. A kernel task also syncs every writable ext2, ext3 and ext4 mount every 5 s (fixed; no `commit=` option). `sync()` returns nothing but sets `errno` to `EIO` when a filesystem could not be written (a USB volume whose drive was unplugged, a failed flush) after syncing the others; the `sync` program prints `sync: Input/output error` and exits 1 then.
- **Processes:** `getpid`, `getppid`, `getpgrp`, `getpgid`, `setsid`, `getsid` and `_exit`. The kernel starts init in a session of its own without a controlling terminal; a child joins its parent's session and controlling terminal unless it is started with `POSIX_SPAWN_SETSID`. `setsid` starts a session without a controlling terminal and fails with `EPERM` for a group leader, which every command the shell starts is. `tcgetpgrp` works on the caller's controlling terminal and on a pseudo-terminal master, where it returns the slave's foreground group (`ENOTTY` on others). `tcsetpgrp` only names a group of the caller's session there, otherwise `EPERM`. On the controlling terminal a background group's read gets `SIGTTIN`, and its `tcsetattr` or `tcsetpgrp` gets `SIGTTOU`, both of which stop the group by default; the call runs again once the group continues. A read that ignores or blocks `SIGTTIN` fails with `EIO`; a change that ignores or blocks `SIGTTOU` goes ahead, which is how a shell takes the terminal back. An orphaned group gets `EIO` instead of the signal. Writes from the background are allowed, as with `stty -tostop`. On another terminal there is no such check. Besides the console, pseudo-terminal slaves are terminals (see `stdlib.h`). `setpgid` is not provided: groups are chosen when `posix_spawn` starts the child.
- **Users and groups** (`docs/design/security.md`). Every process has a real, an effective and a saved uid and gid and up to four supplementary groups, all 0 for init and what descends from it. `getuid`, `geteuid`, `getgid`, `getegid`, `getgroups` (the supplementary groups only; `getgroups(0, NULL)` counts them, `EINVAL` for a list too small), `getresuid` and `getresgid` read them in one kernel call, so the three of an id are one moment. `setuid` and `setgid` are POSIX's, decided by the kernel in one step on the process's credentials at that moment: with effective uid 0 and the `Identity` right all three ids become the argument (and the supplementary groups go when the uid is not one the process held), otherwise only the effective id changes, to the real or the saved one, else `EPERM`; a value of `(uid_t)-1` is `EINVAL`. `seteuid` and `setegid` change the effective id only, by the same rule; `setresuid` and `setresgid` take the three ids, each `(uid_t)-1` to keep it. A uid 0 process that holds no `Identity` cannot become another user. Once none of a process's three uids is 0 it cannot get a right back that it lost, whatever it does. `getlogin` is `"root"` for a process whose real uid is 0 and fails with `ENXIO` for any other until there are accounts. `issetugid` is nonzero for a process the kernel started through a set-id program (none can be started yet), and for what it starts with a plain `posix_spawn`.
- **Sleeping:** `sleep` and `usleep`.
- **`environ`.**
- **`sysconf`:** `_SC_NPROCESSORS_ONLN` and `_SC_NPROCESSORS_CONF` (the same, from `/proc/stat`), `_SC_PAGESIZE` and `_SC_OPEN_MAX` (the soft `RLIMIT_NOFILE` limit, through `getrlimit`); other names fail with `EINVAL`.
- **`sbrk`:** moves the end of the heap that `malloc` also uses. A negative increment returns the whole pages above the new end to the kernel, and going below the heap's start fails with `EINVAL`. `malloc` never lowers the break below memory a program got from `sbrk` itself. `brk` is not provided.

Not provided:
- `fork` and the `exec*` family, because processes start with `posix_spawn`
- `fstatat`, `unlinkat` and the other `*at` functions but `openat`, `readlinkat`, `symlinkat` and `linkat`
- `fchmod`, `fchown` and the account functions (`getpwnam`, `getgrnam`; no account files yet)
- `setreuid`, `setregid`, `setgroups` and `initgroups` (a spawner chooses a child's groups with `posix_spawnattr_setcredentials_np`)
- `fsync`, `fdatasync` and `syncfs` (`sync` covers every filesystem), and `ftruncate` on anything but a memory object

### `dirent.h`

`opendir`, `readdir`, `rewinddir` and `closedir`.

- **Entries:** each has `d_ino`, `d_type` and `d_name` (up to `NAME_MAX` bytes and a terminator). `d_ino` is the `st_ino` that `lstat` reports for the entry (for a mount point, its filesystem's root), or 0 when the filesystem cannot tell. `d_type` is `DT_REG`, `DT_DIR`, `DT_LNK`, `DT_CHR`, `DT_BLK`, `DT_FIFO` or `DT_SOCK` at Linux's values, or `DT_UNKNOWN` for an ext2 device node, FIFO or socket, so a listing needs no `stat` to tell directories and links apart.
- **Paths:** `opendir` resolves its path with `realpath`, so neither a later `chdir` nor a symbolic link changed on the way changes which directory the stream reads.
- **Batches:** `readdir` reads 16 entries at a time through a cursor the kernel keeps its place by. An entry that is there for the whole walk is returned exactly once, except a mount point whose filesystem is mounted or unmounted during the walk, which may be missed or returned twice. A folder that changes during the walk may show an added or removed entry or not, and a renamed or re-created one twice or not at all. `rewinddir` starts again.
- **End and errors:** `readdir` returns null with `errno` unchanged at the end, also for a directory that has been removed. A failed read (`EIO`, `ENOMEM`, `ENOTDIR` for a directory replaced by a file, ...) returns null with `errno` set after the entries before it, and repeats until `rewinddir`, so set `errno` to 0 first to tell the two apart.
- **Left out:** listings do not include `.` and `..`. `scandir`, `telldir`, `seekdir` and `fdopendir` are not provided.

### `spawn.h` and `sys/wait.h`

**`posix_spawn` and `posix_spawnp`.** The path names a program file anywhere the VFS can read: the disk, `/tmp`, or `/system`. A relative path such as `./tool` starts at the working directory. FeatherOS difference: a name without a `/` is looked up in `/system`, so `posix_spawn("ls", …)` runs `/system/ls`, where POSIX would look in the working directory.
- **Programs:** FAT16 has no execute bit, so any regular file may be tried. The kernel checks it like a `/system` program and reads only its segments, so the file's size does not matter; one that is not a valid program fails with `ENOEXEC`, as do devices, one whose segments need more memory than a process may have fails with `ENOMEM`, one open for writing with `EBUSY`, a directory with `EISDIR`, and a missing file with `ENOENT`.
- **Arguments:** the kernel always makes the path its `argv[0]`, or the bare name for a program in `/system`.
- **Errors:** the path or an argument containing a double quote fails with `EINVAL`. A command line or environment over the limits fails with `E2BIG`; the path counts toward the 1023-character command line (16 words at most), and must resolve to at most 1023 characters with components of at most `NAME_MAX` (`ENAMETOOLONG`). A path of up to about 1000 characters therefore fits as an argument.
- **Console:** by default the child takes the console until it exits.
- **PATH:** `posix_spawnp` runs the first regular file it finds in the directories of the caller's `PATH`, or `/bin:/sbin:/system` when `PATH` is unset; empty entries are skipped rather than meaning the working directory. A file name holding a `/` is used as it is. Unlike `execvp`, a file that is not a program is not run as a shell script; `posix_spawnp` returns `ENOEXEC`.

**Attributes.** The supported flags are:

| Flag | Effect on FeatherOS |
| --- | --- |
| `POSIX_SPAWN_SETSID` | The child leads a new session: Ctrl+C stops at it, and it may call `reboot`. Since the file actions run in the parent, the child takes the terminal at its descriptor 0 as its controlling terminal if no session has it, as if it had opened it. init starts the shell this way. |
| `POSIX_SPAWN_SETPGROUP` | The child joins the attributes' process group: 0 for a new one it leads, or an existing group that is the caller's or holds one of the caller's children. Others fail with `EINVAL`. |
| `POSIX_SPAWN_BACKGROUND` | FeatherOS: the child's group does not take the console. With a new group, that makes a background job, which a console read stops with `SIGTTIN`. Without this flag, the child's group becomes the foreground group, as if the caller had called `tcsetpgrp`. |

Other flags fail with `EINVAL`.

**File actions.** `posix_spawn_file_actions_adddup2`, `addopen` and `addclose` run in order, at most 8 per spawn. The C library applies them to the caller's own descriptors around the `Spawn` syscall and puts those back afterwards. Another thread using those descriptors meanwhile would see the child's, so spawn with file actions from one thread at a time. A failing action makes `posix_spawn` return its error without starting the child. `addopen` paths are shorter than `PATH_MAX`, and opens with `O_NOCTTY`, so the caller never takes the terminal meant for the child.

**`waitpid` and `wait`.** They use the Linux status encoding with `WIFEXITED`, `WEXITSTATUS`, `WIFSIGNALED`, `WTERMSIG`, `WIFSTOPPED`, `WSTOPSIG` and `WIFCONTINUED`, and the options `WNOHANG`, `WUNTRACED` (also report a child that stopped) and `WCONTINUED` (also report one that `SIGCONT` continued). Each stop or continue is reported once, and a newer one replaces one not yet reported. A CPU exception reports signal 11 (`SIGSEGV`).

**FeatherOS attributes** (`SpawnWith`, syscall 87). `posix_spawnattr_setcredentials_np(attr, user, group, groups, count, mask)` (at most 4 groups, a mask of at most `0777`), `posix_spawnattr_setrights_np`, `posix_spawnattr_setdirectory_np(attr, path)` and `posix_spawnattr_setdescriptors_np(attr, count)` (the child inherits only descriptors numbered below `count`, not close-on-exec ones). A request is judged before the program is looked for, so a refused one is `EPERM` even for a missing file. An identity asked for without rights gives the child none of `Service` and `Identity` unless the target is uid 0. The kernel refuses with `EPERM` an identity or a right the caller may not give and with `EINVAL` a malformed request; a refused or failed spawn starts nothing. Attributes that use none of these start the child with the plain `Spawn`, as before. A file action that replaces or closes a close-on-exec descriptor of the caller leaves it close-on-exec afterwards.

A `pid` of -1 waits for any child `posix_spawn` started, 0 for one in the caller's process group, and -n for one in group n, by polling every 10 ms.

### `signal.h`

`sigaction`, `signal`, `kill`, `raise`, `sigprocmask`, `sigemptyset`, `sigfillset`, `sigaddset`, `sigdelset` and `sigismember`, with `pause` in `unistd.h` and `strsignal` in `string.h`. Signals have Linux's numbers: `SIGHUP`, `SIGINT`, `SIGQUIT`, `SIGILL`, `SIGTRAP`, `SIGABRT`, `SIGBUS`, `SIGFPE`, `SIGKILL`, `SIGUSR1`, `SIGSEGV`, `SIGUSR2`, `SIGPIPE`, `SIGALRM`, `SIGTERM`, `SIGCHLD`, `SIGCONT`, `SIGSTOP`, `SIGTSTP`, `SIGTTIN`, `SIGTTOU` and `SIGWINCH`.

- **Delivery:** a handler runs when the program next returns from the kernel, after a syscall or when a timer tick preempts it, so `raise` returns after its handler has run. The handler gets only the signal number. While it runs, the signal and `sa_mask` are blocked, unless `SA_NODEFER`; `SA_RESETHAND` puts the default action back first. `signal` installs a handler that stays, as glibc's does. `sigaction` fails with `EINVAL` for a handler outside user space (Linux accepts it and kills the program with `SIGSEGV` at delivery).
- **Interrupted calls:** `read` and `write` on the console or a pipe, `waitpid`, `sleep`, `nanosleep` and `pause` fail with `EINTR` once a signal arrives (`sleep` returns the seconds left, and `nanosleep` the time left). `SA_RESTART` is accepted, but calls are not restarted. A call that only a stop interrupted starts again once the program continues, and a sleep only for the time that was left.
- **Defaults:** most signals end the program; `SIGCHLD`, `SIGCONT` and `SIGWINCH` are ignored. `SIGSTOP`, `SIGTSTP`, `SIGTTIN` and `SIGTTOU` stop every thread of the program until `SIGCONT`, which continues it whatever its action; a signal sent meanwhile waits, except `SIGKILL`. `SIGTSTP`, `SIGTTIN` and `SIGTTOU` do not stop a process whose group is orphaned, one in which no process has a parent in another group of the same session. Sending a stop signal drops a pending `SIGCONT`, and the reverse. `SIGKILL` and `SIGSTOP` cannot be caught, ignored or blocked. A write to a pipe without a reader, or to a TCP connection that can no longer send, raises `SIGPIPE`, so a program sees `EPIPE` only if it ignores or handles it.
- **Faults:** a CPU exception ends the program with `SIGSEGV` and runs no handler.
- **Processes:** a child starts with handlers back at their defaults, while ignored signals and the blocked mask carry over. `kill(1, ...)` fails with `EPERM`, since init cannot be signaled.
- **Not provided:** `SA_SIGINFO` and `siginfo_t`, `SA_NOCLDSTOP`, `sigsuspend`, `sigpending`, `sigaltstack` and `alarm`.

### `strings.h`

`strcasecmp` and `strncasecmp`, for ASCII.

### `regex.h`

`regcomp`, `regexec`, `regerror` and `regfree`, with POSIX's basic and extended syntax, `REG_EXTENDED`, `REG_ICASE`, `REG_NEWLINE`, `REG_NOSUB`, `REG_NOTBOL` and `REG_NOTEOL`, glibc's values for the flags and error codes, and `RE_DUP_MAX` of 255. The engine is in `src/libc/regex_engine.cpp`: a pattern compiles to a program that a Thompson simulation runs in time proportional to the text times the program, so patterns such as `(a*)*b` cannot take exponential time.

- **Matching:** bytes in the C locale. Bracket expressions take ranges by byte value, the twelve `[:class:]` names, and `[=c=]` and `[.c.]` only for a single byte. `REG_ICASE` folds ASCII letters.
- **The whole match** is the leftmost and then longest, as POSIX requires. **Subexpressions** are the first assignment found when alternatives are tried from left to right and repetitions take as much as they can, within that match; POSIX asks for each subexpression in turn to be the longest, which differs for patterns such as `(a|ab)(c|bcd)(d*)` against `abcd` (`a`, `bcd` and the empty string here, `ab`, `c` and `d` by POSIX). A repeated subexpression reports its last iteration, and those nested in it only what matched within that iteration.
- **Back-references** `\1` to `\9` work in both syntaxes (in extended syntax as in glibc), searched by backtracking from each start in turn. A backtracking search that takes more than about 16 million steps fails with `REG_ESPACE`; without back-references that can only happen while finding the subexpressions of a match too long to remember which states were tried (over a million states times bytes).
- **Escapes:** a backslash before a letter or digit other than a back-reference is `REG_EESCAPE`, so GNU's `\w`, `\d` and `\b` are reported rather than taken as plain letters (`\<` and `\>` are plain `<` and `>`), and so are basic syntax's `\+`, `\?` and `\|`, which are GNU operators. A backslash before any other character makes it plain.
- **Undefined cases:** in extended syntax `*`, `+`, `?` and `{` at the start of an expression, a branch or a group are `REG_BADRPT`, `{` always starts an interval, and a `)` without its `(` is a plain character. A pattern's program is limited to 65536 instructions, which nested intervals such as `((a{255}){255}){255}` exceed with `REG_ESPACE`.

### `sched.h`

`sched_getcpu`, the glibc extension, returns the CPU the caller was running on. That may change as soon as it returns. `sched_yield` lets other ready threads run first.

### `pthread.h`

`pthread_create`, `pthread_join`, `pthread_exit`, `pthread_self`, `pthread_equal`, `pthread_attr_init` and `pthread_attr_destroy`. They return an error number rather than setting `errno`.
- **Limits:** at most 16 threads per process, the main one included (`EAGAIN` past that). Each gets a kernel-managed stack of up to 63 pages, growing on demand behind a guard page, so attributes have nothing to set and stack sizes cannot be chosen.
- **Joining:** `pthread_join` refuses the caller itself (`EDEADLK`), the main thread, unknown or already joined threads (`ESRCH`) and detached ones (`EINVAL`). `pthread_detach`, or `PTHREAD_CREATE_DETACHED` in `pthread_attr_setdetachstate`, frees a thread's slot once it ends.
- **Mutexes:** `pthread_mutex_init`, `lock`, `trylock`, `unlock` and `destroy`, with `PTHREAD_MUTEX_INITIALIZER` and the `NORMAL`, `ERRORCHECK` and `RECURSIVE` types through `pthread_mutexattr_settype`. A contended mutex sleeps in the kernel (`FutexWait`); an uncontended lock and unlock make no syscall. `ERRORCHECK` returns `EDEADLK` for a relock by its owner and `EPERM` for an unlock by another thread; `RECURSIVE` counts its owner's locks. There is no `pthread_mutex_timedlock`, robust or priority-inheritance mutexes.
- **Condition variables:** `pthread_cond_wait`, `timedwait`, `signal` and `broadcast`, with `PTHREAD_COND_INITIALIZER` and `pthread_condattr_setclock`. Wakeups may be spurious, as POSIX allows, so wait in a loop. The deadline is on `CLOCK_REALTIME` unless the attributes chose `CLOCK_MONOTONIC`.
- **`pthread_once`:** the first caller runs the routine while later ones sleep until it returns.
- **Keys:** `pthread_key_create`, `pthread_key_delete`, `pthread_getspecific` and `pthread_setspecific`.
  - There are at most `PTHREAD_KEYS_MAX` (128) keys at a time; past that, `pthread_key_create` fails with `EAGAIN`.
  - A thread that ends through `pthread_exit` or by returning calls each key's destructor on its non-null values. It does so for up to `PTHREAD_DESTRUCTOR_ITERATIONS` (4) rounds while destructors set values again. `exit` calls none, as POSIX says.
  - A deleted key's values read as null, even once the key is created again.
  - The values take 2 KiB of each thread's thread-local storage, but only in programs that create a key.
- **Ending:** `exit`, a fault or a terminating signal in any thread ends the whole process. `pthread_exit` ends one thread; in the last thread running it exits as `exit(0)` does. After the main thread calls it, the others still join and detach each other.
- **Signals:** actions are shared; masks are per thread, but there is no `pthread_sigmask` yet (`sigprocmask` sets the calling thread's). Signals sent to the process go to the main thread, or to the first live one after it has ended.
- **Thread-local storage:** `__thread` and `thread_local` work for variables with constant initializers, at most 16 KiB per thread; each thread's copy starts from the program's initial values. `thread_local` objects with constructors and destructors work too.
- **Missing:** read-write locks, barriers, spinlocks, `pthread_cancel`, `pthread_kill` and `pthread_sigmask`.

### `sys/ioctl.h`

`ioctl(fd, TIOCGWINSZ, &size)` and `ioctl(fd, TIOCSWINSZ, &size)`, which do what `tcgetwinsize` and `tcsetwinsize` in `termios.h` do, and include `termios.h` for `struct winsize`. Requests of class 0x46 (`FB_*`, see `<featheros/framebuffer.h>`) go to the `DeviceControl` syscall, whose descriptor must be `/dev/fb0`; `ioctl` reads its variadic argument only for `FB_GET_INFO` and `FB_PRESENT`. On a terminal, other requests fail with `EINVAL`; other descriptors fail with `ENOTTY`.

### `featheros/framebuffer.h`

`/dev/fb0` is the framebuffer of the caller's virtual console, listed in `/dev` when there is a framebuffer. Opening it takes any access mode; the descriptor is close-on-exec and `posix_spawn` never passes it on. `ioctl(fd, FB_GET_INFO, &fb_info)` returns `{width, height, console, dropped_events}` (console 1-4, or 0 on a pseudo-terminal or without one). `ioctl(fd, FB_ACQUIRE, flags)` makes the file the console's owner (`EBUSY` if taken, `ENOTTY` without a virtual console, `SIGTTOU` then `EINTR` for a background process); the console then draws neither text nor status bar and is blank. The argument is an integer, not a pointer, and the call needs it (pass `0UL`); `EINVAL` for a bit other than `FB_ACQUIRE_RAW_KEYS` (1: `Ctrl+C` is only queued as key events and sends no `SIGINT`, until the file is released, closed or its process exits) and `FB_ACQUIRE_KEEP_SCREEN` (2: the screen is not blanked and keeps its pixels until the first present). A repeated acquire by the owner returns 0 and keeps the first flags; `Alt+F1` to `Alt+F4` switch consoles whatever the flags. `ioctl(fd, FB_PRESENT, &fb_present)` copies a `0x00RRGGBB` rectangle of `pixels` (rows `stride` pixels apart) to `x`, `y`, clipped to the screen (`EINVAL` for `flags` other than 0, a dimension above 16384, a stride below the width or a file that is not the owner; `EFAULT` for unreadable pixels). `FB_RELEASE` gives the screen back and the console repaints whole; the last close and the process's exit release too. `write` fails with `EINVAL`, `lseek` with `ESPIPE`.

The owner reads its keys from the same descriptor, as whole 8-byte `struct fb_event {uint16_t code; uint8_t kind; uint8_t modifiers; uint32_t time_ms;}` records:
- **Kinds.** `FB_EVENT_RELEASE` 0, `FB_EVENT_PRESS` 1, `FB_EVENT_REPEAT` 2 (Linux's `EV_KEY` values), `FB_EVENT_SHOWN` 3, `FB_EVENT_HIDDEN` 4. The first event after `FB_ACQUIRE` is `SHOWN` or `HIDDEN`. `code` is a `KEY_*` (Linux's names and numbers for every key the PS/2 and virtio-input keyboards report; `KEY_PAGEUP`, `KEY_KP0` and so on); `SHOWN` and `HIDDEN` have code 0 and modifiers 0. `modifiers` is the state after the event: `FB_MOD_SHIFT` 1, `FB_MOD_CONTROL` 2, `FB_MOD_ALT` 4 and `FB_MOD_SUPER` 16 (the Meta keys, `KEY_LEFTMETA` 125 and `KEY_RIGHTMETA` 126; left and right merged) and `FB_MOD_CAPS_LOCK` 8 (the lock state). `time_ms` is `CLOCK_MONOTONIC` in milliseconds modulo 2^32.
- **`read`** returns 8·n bytes for 1 <= n <= min(length / 8, 64), blocking until there is an event unless the file is `O_NONBLOCK` (from `open` or `fcntl(F_SETFL)`), then `EAGAIN`. Length 0 returns 0, a length of 1 to 7 gives `EINVAL`, a file that owns no console (not acquired, released, or released by another thread while this one waited) gives `EINVAL`, an unwritable buffer `EFAULT` and a signal `EINTR` (`SA_RESTART` is not honored). A `close` does not wake a blocked read.
- **`poll`** reports `POLLIN` while events wait and `POLLERR` for a file that owns no console.
- **Key streams.** Each key's events are one press, repeats, one release; the keyboard's second press of a held key is the repeat (QEMU sends none by itself). Alt+F1 to Alt+F4 switch consoles and are not queued, but the Alt press is. When the console is hidden the program gets a release for every key that was down, then `HIDDEN`, and no key events until `SHOWN`; keys still held then start with a press. No key reaches the console's terminal while it is owned. Ctrl+C also sends `SIGINT` to the console's foreground group (not the session leader), whatever `ISIG` says and without echoing `^C`, and is queued too; Ctrl+Z is only queued.
- **Overflow.** The queue holds 64 events, two kept for `SHOWN` and `HIDDEN`; events that do not fit are dropped, never overwritten, and counted in `fb_info.dropped_events` since the acquire. When it grows, treat every key as released.

Swift sees it as the module `featheros_framebuffer`. The console understands the VT100 sequences listed in `docs/development.md`.

### `termios.h`

`tcgetattr`, `tcsetattr`, `cfmakeraw` and `tcflush` on any terminal; other descriptors fail with `ENOTTY`. `tcflush(TCIFLUSH)` and `TCIOFLUSH` drop the input typed but not yet read, with a read's access (`EIO` outside the terminal's session, `SIGTTIN` for a background group); `TCOFLUSH` only checks the descriptor, since output is never buffered. The constants have FeatherOS's own values.
- **Window size:** `tcgetwinsize` and `tcsetwinsize` from POSIX 2024, with `struct winsize`, on a terminal or a pseudo-terminal master, which stands for its slave. Getting fills `ws_row` and `ws_col` and leaves the pixel sizes 0; the console's size is the text area below the status bar (80×24 without a framebuffer), and a new pty's is 80×24. Setting ignores the pixel sizes, works from either end of a pty and from any process, as on Linux, and a change sends `SIGWINCH` to the terminal's foreground group. Other descriptors fail with `ENOTTY`.
- **What has an effect:** `ICANON`, `ECHO` and `ISIG` in `c_lflag`, `ICRNL` in `c_iflag`, and `c_cc[VMIN]` and `c_cc[VTIME]` for non-canonical reads, with the POSIX meanings. The console's settings start with all four flags on, `VMIN` 1 and `VTIME` 0.
- **Accepted without effect:** the other flags that `cfmakeraw` clears (`BRKINT`, `IXON`, `OPOST`, `IEXTEN`, …). The console never changes output, and `tcgetattr` always reports `OPOST` and `CS8`. `VINTR`, `VSUSP`, `VERASE` and `VEOF` report Ctrl+C, Ctrl+Z, Backspace and Ctrl+D but cannot be changed, and there is no end-of-file key yet.
- **UTF-8 in canonical mode:** the line discipline treats bytes above 0x7F as UTF-8 and edits by character: Backspace erases a whole sequence, a character joins the line only whole, a stray continuation byte or a truncated sequence is kept as bytes and the console draws it as U+FFFD, and the echo is the bytes typed. The libc's `"C"` locale is unchanged (`isalpha` and the like see ASCII only); `vi` is byte-based and shows a byte above 0x7F typed in it as `?`.
- **FeatherOS's own flag:** with `FEATHEROS_WAKE_ON_OUTPUT` in `c_lflag`, a non-canonical read with `VMIN` above 0 that has no byte yet returns 0 once output from other programs or the kernel reached the console and paused for a tenth of a second, with the cursor moved to the start of a row. The shell's line editor uses it to draw its prompt again below a service's message.
- **Actions:** `TCSANOW`, `TCSADRAIN` and `TCSAFLUSH` all apply at once; `TCSAFLUSH` keeps input already typed.
- **Who may change them:** on the controlling terminal, the foreground group; a background group gets `SIGTTOU` (see Processes). When the program that changed them exits, the console returns to the defaults, so a program that crashes in raw mode does not leave the shell there.
- **Missing:** `cfgetispeed` and the other speed functions, `tcdrain` and `tcsendbreak`.

### `sys/reboot.h`

`reboot(RB_POWER_OFF)` and `reboot(RB_AUTOBOOT)`, with Linux's values. Only init and session leaders may call it. The kernel then stops every process, flushes the disk, and powers off or restarts. Anyone else gets `EPERM`.

### `sys/mount.h`

`mount(source, target, filesystemtype, mountflags, data)` and `umount(target)`, with Linux's signatures. Each partition has its own filesystem instance, which keeps its contents while unmounted and can be mounted at one point at a time (volumes of one type mount side by side), so `filesystemtype` and `source` name an instance, as `/proc/mounts` shows them: `ext4` `vda1` (the virtio disk's first partition, the root), `fat16` `vda2` (its second, which nothing mounts at boot), `ext3` `vda3`, `ext4` `vda5` (the test disk's second ext4, a logical partition) and `ext2` `vda6`, `initramfs` `initramfs`, `devfs` `devfs`, `procfs` `procfs`, and `tmpfs` `tmp` or `etc`. Differences from Linux:

- `mountflags` may only be `MS_RDONLY`, `MS_REMOUNT`, `MS_NOEXEC` (nothing on the mount runs) and `MS_SETUID` (Linux has no such flag, it is the default there: here setuid bits count only on a mount that asks, ext2, ext3 and ext4 only), and `data` is null or `owner=<uid>` (`EINVAL` otherwise). `owner=` squashes a new mount: every node reports that user as owner and group with mode 0700 (directories) or 0600 (others), stored owners and modes grant nothing and stay unchanged, new nodes are stored as root, and symbolic links that leave the volume are not followed; it combines with neither `MS_SETUID` (`EINVAL`) nor `MS_REMOUNT`. A remount sets `MS_NOEXEC` and `MS_SETUID` as given (`EINVAL` for `MS_SETUID` on a squashed mount, FAT or tmpfs). `/proc/mounts` lists `noexec`, `suid` and `owner=<uid>` after `rw` or `ro`. There is no bind or move, and no `umount2` or lazy unmount. Without `MS_RDONLY` a mount is read-write, except where the filesystem cannot be written (the initramfs, `/proc`) or refuses it (an ext2, ext3 or ext4 volume that was not cleanly unmounted or has errors recorded, or has a journal or features the core does not take, mounts read-only with a kernel log line; ext3 and ext4 are read-write otherwise, and a writable mount replays a journal that needs recovery); after a journal abort or an ext2 error with remount-ro the mount shows `ro` from that call on); `/proc/mounts` shows which. Writes to a read-only mount fail with `EROFS`.
- `MS_REMOUNT` changes the mode of the mount at `target` (`MS_RDONLY` for read-only, else read-write) and ignores `source` and `filesystemtype`, which may be null. It works on every mount, the root included, and changes only that mount. A read-only remount of ext3 or ext4 closes the journal (the partition is clean while mounted) and of ext2 marks it clean; a read-write one follows a fresh mount's rules (it replays a journal that needs it). `EINVAL` for a path that is not a mount point and for `/dev`, `ENOENT` for a missing one, `EBUSY` for a read-only remount while a file on the mount is open for writing and for a read-write one that must replay the journal while any file on it is open, `EROFS` for a read-write remount of a read-only kind (`/system`, `/proc`) or of a mount the core refuses to write (an unclean or errored volume, unknown features, an aborted journal), and `EIO` if the journal could not be closed. A refusal after a successful mount is sticky: once a journal aborted, `remount,rw` gives `EROFS` and only `umount` followed by `mount` (which replays the journal) brings it back, while `remount,ro` gives 0 and writes nothing. An ext2 volume without a journal keeps showing `rw` after an I/O error and each failing change gives `EIO`. `/system` and `/proc` give 0 for read-only and `EROFS` for read-write; remounting the same mode again writes nothing.
- An unknown type fails with `ENODEV`, a source the type does not have with `ENOENT`, and an instance mounted elsewhere, or a target that is already a mount point, with `EBUSY`. Mounting over a mount point is not stacking.
- `target` need not exist, as the built-in mount points have no directory on the disk, but its parent must (`ENOENT`), and an existing one must be a directory (`ENOTDIR`).
- `umount` fails with `EINVAL` for a path that is not a mount point and `ENOENT` for one that does not exist. It fails with `EBUSY` while a file on the mount is open, a process's working directory is inside it, or another mount point lies inside it, so `/` can never be unmounted from a running shell. Terminal descriptors from `/dev` (`/dev/tty`, `/dev/ttyN`, `/dev/pts/N`) do not keep `/dev` busy. The filesystem's data is flushed to the device first, and an ext3 or ext4 journal is closed, leaving the partition clean.
- There are no users, so neither call fails with `EPERM`.

### `sys/resource.h`

`getrlimit` and `setrlimit` with `struct rlimit`, `rlim_t` and `RLIM_INFINITY`, for `RLIMIT_NOFILE` (7) and `RLIMIT_NPROC` (6, FeatherOS's own meaning: the caller's cap on live or unwaited children, 16 at start and not inherited, up to 128 for a process that holds the `Identity` right, `EPERM` above; the cap is clamped to the ceiling the caller's rights give at the moment of each spawn, so losing `Identity` (a `Restrict`) lowers it at once, and `getrlimit` reads the clamped cap with the ceiling as its maximum, which `setrlimit` checks and does not keep; a full cap, also one lowered below the live children, makes `posix_spawn` fail with `EAGAIN`, not `ENOMEM`; `waitpid(-1)` tracks up to 128 children); any other resource fails with `EINVAL`, a bad pointer with `EFAULT`. The limits belong to the process, so its threads share them, and `posix_spawn` hands them to the child.

- The soft limit starts at 256 and the hard limit at 1024, which is also the ceiling: `setrlimit` can lower either limit and raise the hard limit again as far as 1024, with no users to ask. A soft limit above the hard one fails with `EINVAL`, a hard limit above 1024 (`RLIM_INFINITY` included) with `EPERM`. A soft limit of 0 is allowed.
- Lowering the soft limit closes nothing: descriptors at or above it keep working, but no new descriptor gets a number at or above it (`EMFILE`), `dup2` to such a number fails with `EBADF`, `fcntl(F_DUPFD)` with such a minimum with `EINVAL`, and `poll` takes at most that many entries.
- There is no `getrusage`, `prlimit` or other resource (`RLIMIT_STACK`, `RLIMIT_AS` and the rest), and no `RLIM_SAVED_*`.
- The shell's `ulimit -n` prints the soft limit, `ulimit -n N` sets it, `ulimit -Hn` and `ulimit -Hn N` do the same for the hard limit, and a soft limit above the hard one asks for the hard limit to rise with it (`ulimit -n 2000` fails with `Operation not permitted`).

### `sys/mman.h`

`mmap`, `munmap`, `PROT_NONE`, `PROT_READ`, `PROT_WRITE`, `PROT_EXEC`, `MAP_SHARED`, `MAP_PRIVATE`, `MAP_FIXED`, `MAP_ANONYMOUS` (also `MAP_ANON`), `MAP_FAILED`, `memfd_create` and `MFD_CLOEXEC`, with Linux's values. Anonymous memory and memory objects (M36).

- `mmap` accepts exactly `MAP_PRIVATE | MAP_ANONYMOUS` with descriptor -1 and offset 0, or exactly `MAP_SHARED` with a memory object's descriptor, and `PROT_READ` or `PROT_READ | PROT_WRITE`; every other combination is `EINVAL` (`PROT_NONE`, `PROT_EXEC`, `MAP_FIXED`, `MAP_PRIVATE` or `MAP_SHARED` mixed with the other kind, a descriptor or offset on an anonymous map), as is a length of 0. The kernel chooses the address, so the hint is ignored. The pages are zeroed and mapped at once, never on a fault, and are never executable; a store to a `PROT_READ` mapping ends the program like any other bad access.
- `ENOMEM` when the length passes the process's 16384 pages, the pages left under that limit, physical memory, the mapping window or the 256 mappings a process may have run out; then nothing is mapped and nothing is charged. Mappings count against the same page limit as the heap and stacks, so `sbrk` and `mmap` share the 64 MiB.
- `munmap` needs a page-aligned address (`EINVAL` otherwise, as for length 0 and a range outside the mapping window) and rounds the length up. Pages in the range that are not mapped are skipped and give no error, so a range may span several mappings or holes, and unmapping the middle of a mapping leaves two. It fails with `ENOMEM` only when the process already has 256 mappings and the call would make 257. A thread that touches an unmapped page ends the process, and a system call that copies through one fails with `EFAULT`.
- `mmap(MAP_SHARED)` maps `length` bytes (rounded up to pages) of a **sized** memory object from `offset`, which must be a multiple of the page size; the descriptor may be closed afterwards, since the mapping keeps the object, and several processes, or one process several times, may map it, at different offsets too. `EINVAL` for an unsized object, a negative or unaligned offset and `offset + length` past the object's size; `ENODEV` for a pipe, file, terminal or socket (there are no file-backed mappings, so `MAP_SHARED` of a file is not Linux's shared file mapping); `EBADF` for a descriptor that is not open (also -1). One call maps at most 16384 pages; the pages are not charged to the caller's page limit (the process that sized the object pays), and a mapping of a hundred objects does not shrink what `sbrk` and anonymous `mmap` may use. A `PROT_READ` mapping ends the program on a store, and a system call that would write into it fails with `EFAULT`; no mapping is executable. A mapped object is freed when its last mapping, in any process, and its last descriptor are gone: a process's mappings go when its last thread ends, before the parent reaps it, so a zombie keeps nothing. Linux differs in: no `MAP_FIXED`, `mprotect` or `msync`, no sealing, one fixed size per object, and the kernel populates every page when the map is made.
- There is no `mprotect`, `mremap`, `msync`, `mlock`, `madvise` or file-backed mapping, and `malloc` does not use `mmap`.
- `memfd_create(name, flags)` returns a descriptor for a memory object with no memory; `name` is ignored and `flags` may only hold `MFD_CLOEXEC` (`EINVAL` otherwise; no sealing, no `MFD_ALLOW_SEALING`). `ftruncate` sizes it **once**: the length is rounded up to whole pages, 0 leaves it empty, the same page count again succeeds, and any other size is `EINVAL` (an object never grows or shrinks, so a mapping never loses a page). `EFBIG` above 65536 pages (256 MiB), `ENOMEM` when the frames, half of the machine's frames for all objects together or the caller's page limit run out (nothing is allocated then), `EINVAL` for a negative length or a descriptor that is not a memory object. The frames are zeroed and count against the process that called `ftruncate`, in a count of their own with the same 16384-page limit as its other pages, until the object is destroyed (last descriptor closed and last mapping gone), also if that process has exited by then. `read`, `write` and `lseek` give `EINVAL`; `fstat` shows a regular file (`S_IFREG`, 0600) whose size is the page count in bytes, so `ftruncate(fd, 100)` reads back as 4096. `dup` and inheritance share the object, and `MFD_CLOEXEC` closes it on `posix_spawn`.

### `sys/socket.h`, `netinet/in.h`, `arpa/inet.h`, `netinet/ip_icmp.h`, `netinet/icmp6.h`, `sys/time.h`

Sockets are descriptors: `read`, `write`, `close`, `dup`, `fstat` (`S_IFSOCK`), `poll` and inheritance work on them as on files.
- **Calls:** `socket`, `bind`, `connect`, `listen`, `accept`, `accept4` (with `SOCK_CLOEXEC` and `SOCK_NONBLOCK`), `send`, `sendto`, `recv`, `recvfrom`, `shutdown` (`SHUT_RD`, `SHUT_WR`, `SHUT_RDWR`), `getsockname`, `getpeername`, `setsockopt`, `getsockopt` and `socketpair` (local sockets only, see `sys/un.h` below), with Linux's constants (`AF_INET`, `AF_INET6`, `AF_UNIX`/`AF_LOCAL`, `SOCK_STREAM`, `SOCK_DGRAM`, `SOCK_CLOEXEC`, `SOCK_NONBLOCK`, `IPPROTO_*`, `SOL_SOCKET`, `SOMAXCONN`). Receive `flags` may only hold `MSG_DONTWAIT`, and send `flags` `MSG_DONTWAIT` and `MSG_NOSIGNAL`. `recvfrom` truncates a datagram that does not fit and drops the rest, without `MSG_TRUNC`.
- **TCP:** `socket(AF_INET or AF_INET6, SOCK_STREAM, 0 or IPPROTO_TCP)`. `connect` blocks until the connection is open or fails (`ECONNREFUSED`, `ETIMEDOUT` after about a minute, `ENETUNREACH`), and Ctrl+C abandons it with `EINTR`. `listen` keeps up to 16 connections for `accept`, a larger backlog being cut down. `send` and `write` block until all the data is buffered; on a connection that can no longer send they fail with `EPIPE` and raise `SIGPIPE`, unless `MSG_NOSIGNAL` is given, or with `ECONNRESET` after a reset. `recv` and `read` return what has arrived, up to 1480 bytes a call, and 0 at the end of the stream. `close` sends what is buffered and then FIN in the background, or a reset when received data was never read. Ports are bound as if `SO_REUSEADDR` were set. There is no urgent data, `SO_LINGER`, `TCP_NODELAY` (there is no Nagle algorithm to turn off) or keep-alive.
- **Datagrams:** UDP sockets, `socket(AF_INET or AF_INET6, SOCK_DGRAM, 0 or IPPROTO_UDP)`, and Linux's unprivileged ping sockets, `socket(AF_INET, SOCK_DGRAM, IPPROTO_ICMP)` and `socket(AF_INET6, SOCK_DGRAM, IPPROTO_ICMPV6)`. A UDP socket is bound to a port from 49152 up on its first `sendto` unless `bind` chose one; an `AF_INET6` socket is IPv6-only, as with `IPV6_V6ONLY`. Broadcasts need no `SO_BROADCAST`, and a datagram to port 0 fails with `EINVAL`. Each socket queues up to 8 datagrams of up to 1480 bytes. For a ping socket, a program sends an ICMP echo request (`struct icmphdr` from `netinet/ip_icmp.h`, type `ICMP_ECHO`, or `struct icmp6_hdr` from `netinet/icmp6.h`, type `ICMP6_ECHO_REQUEST`), and the kernel fills in the identifier and checksum; `recvfrom` returns the replies to it, ICMP header included, without the IP header. `connect` on a datagram socket picks the peer that `send` and `write` go to and the only one it receives from; after an ICMP port unreachable error from that peer, the next `send` or `recv` fails with `ECONNREFUSED` and `poll` reports `POLLERR` until then. Unconnected sockets get no ICMP errors (there is no `IP_RECVERR`). Other families and types fail with `EAFNOSUPPORT` or `EPROTONOSUPPORT`.
- **Non-blocking:** with `O_NONBLOCK` on the socket (`SOCK_NONBLOCK`, `accept4` or `fcntl`) or `MSG_DONTWAIT` on one call, `accept`, `recv` and `send` fail with `EAGAIN` where they would wait; a stream `send` buffers what fits and returns its length. A non-blocking TCP `connect` fails with `EINPROGRESS` while the handshake goes on in the background, then `EALREADY` until it ends; `poll` reports `POLLOUT` once it has, with `POLLERR` too if it failed, and `getsockopt(SO_ERROR)` (or another `connect`) tells why. A datagram `send` never waits for queue space, but can still wait a few seconds for address resolution.
- **Options:** `SO_RCVTIMEO`, which takes a `struct timeval` from `sys/time.h`; a receive or `accept` that waits that long fails with `EAGAIN`. `SO_REUSEADDR` is accepted and changes nothing. `getsockopt` reads `SO_RCVTIMEO` and `SO_ERROR`: a failed TCP connection's error, which stays, or a connected UDP socket's ICMP error, which reading clears. `SO_PEERCRED` (a `struct ucred`) and `SO_PEERCRED_FEATHER` (a `struct feather_peer_credentials`) are for local sockets only. Others fail with `ENOPROTOOPT`.
- **Addresses:** `sockaddr_in`, `sockaddr_in6` and `sockaddr_storage` have Linux's layouts. `htons`, `htonl`, `ntohs` and `ntohl`. `inet_pton` and `inet_ntop` handle `AF_INET` and `AF_INET6`. For IPv4, `inet_pton` takes exactly four decimal parts without leading zeros, as POSIX asks; for IPv6 it takes `::` compression and a trailing dotted IPv4 part but no `%zone`, and `inet_ntop` writes the RFC 5952 form, without the dotted form for IPv4-mapped addresses. `in6addr_any`, `in6addr_loopback`, `IN6ADDR_ANY_INIT` and `IN6ADDR_LOOPBACK_INIT` exist; `sin6_scope_id` is ignored, since there is one interface.
- **`sendmsg` and `recvmsg`** (with `struct msghdr`, `struct cmsghdr`, `CMSG_ALIGN`, `CMSG_LEN`, `CMSG_SPACE`, `CMSG_DATA`, `CMSG_FIRSTHDR`, `CMSG_NXTHDR` in Linux's 64-bit layout, `MSG_CTRUNC`, `MSG_CMSG_CLOEXEC`, and `struct iovec` from `sys/uio.h`; there is no `readv` or `writev`): on an IP socket they work as `send` and `recv` (descriptors in the control data are `EINVAL`) with differences. The kernel call takes one buffer, so `sendmsg` gathers several non-empty `iovec` entries into one message when together they are at most 64 KiB (one datagram on a UDP socket; for a local stream the bytes in order, with the descriptors on the first byte), and above that makes one kernel call per entry in order and stops at the first partial one, so each entry is then its own datagram on a UDP socket (with `msg_name` set, which only an IP socket takes, the entries are always gathered into one datagram of at most 1 MiB, as `sendto`, and `EMSGSIZE` for more); `recvmsg` fills the first non-empty entry only and stores no sender (`msg_namelen` becomes 0, so use `recvfrom` for that). `msg_controllen` after `recvmsg` is `CMSG_SPACE` of the received descriptors, or the buffer's length when that is smaller (a buffer of `CMSG_LEN` gets them without padding, as on Linux); nothing is written past the length given. `msg_flags` holds only `MSG_CTRUNC`, and the flags that `send` and `recv` take are the only ones allowed (`MSG_CMSG_CLOEXEC` also for `recvmsg`; others `EINVAL`). Local sockets are described under `sys/un.h`.
- **Missing:** `getsockopt` options other than the three above.

### `sys/uio.h`

`struct iovec` only, for `sendmsg` and `recvmsg` (see `sys/socket.h`); `readv` and `writev` do not exist.

### `sys/un.h`, local sockets

`struct sockaddr_un` (`sun_family`, `sun_path[108]`, Linux's layout), `AF_UNIX`, `AF_LOCAL`, `PF_UNIX`, `PF_LOCAL`, `socketpair`, `SO_PEERCRED`, `struct ucred`, `sendmsg`, `recvmsg` and `SCM_RIGHTS` (M36). Local sockets are `SOCK_STREAM` only (`SOCK_CLOEXEC` and `SOCK_NONBLOCK` as for IP sockets, protocol 0): `socket(AF_UNIX, SOCK_DGRAM, 0)` and `socketpair(AF_UNIX, SOCK_DGRAM, 0, ...)` fail with `EPROTONOSUPPORT`, and `socketpair` for another family with `EOPNOTSUPP`. A local socket is its own kind of descriptor; the calls above work on it as the notes here say, and an IP socket behaves exactly as described in the previous section.
- **Who may bind and connect:** a name starting `feather-` (after the zero byte) is reserved: `bind` needs the `Service` right and real and effective uid 0 (`feather-user-` names `Service` alone), and `connect` is free. Any other name needs the `Ipc` right to `bind` or `connect`. The refusal is `EPERM`, before any other result of the call. `listen`, `accept`, `socketpair` and reading and writing a socket one holds need no right.
- **Names are abstract, as on Linux:** `sun_path[0]` is a zero byte and the name is the bytes the address length covers after the family (`offsetof(struct sockaddr_un, sun_path) + n`), 1 to 107 of them, the leading zero included and further zeros part of the name. There is no socket file: a path (first byte not 0), an address with no path at all (so no autobind), and a name over 107 bytes, which includes `sizeof(struct sockaddr_un)` as the length (Linux takes all 108 bytes as the name), are `EINVAL`. A name belongs to the socket that bound it until its last descriptor closes, even if it never listened; `bind` to a taken name is `EADDRINUSE`, a second `bind` on one socket and a `bind` on a connected socket are `EINVAL`, and at most 128 names exist at once (`ENOBUFS`).
- **Addresses out:** `getsockname`, `getpeername` and `accept` store the family and the name with its real length; a socket that has no name (an unbound one, an unnamed client) gives the family alone, length 2. The address is cut to the caller's buffer and `*length` reports what the whole address needs, as POSIX asks. A client sees the listener's name as its peer's, and an accepted connection has the listener's name as its own.
- **Connecting:** `listen` needs a bound socket (`EINVAL` otherwise) and keeps 1 to 16 connections for `accept` (0 counts as 1, more is cut to 16; `listen` again changes the limit). `connect` makes the connection at once, so the client may write before the server calls `accept`, and fails with `ECONNREFUSED` when nothing listens on the name (a bound socket that has not called `listen` does not), `EISCONN` on a connected socket and `EINVAL` on a listening one. With the backlog full it waits until a connection is accepted, the listener closes (`ECONNREFUSED`) or a signal comes (`EINTR`), and non-blocking it fails with `EAGAIN` and no `EINPROGRESS`. `accept` on a socket that is not listening is `EINVAL`. When `accept` cannot get a descriptor (`EMFILE`), the connection it took is closed, and its client sees a hang-up. Closing a listener hangs up the clients still in its backlog.
- **Data:** each direction holds 64 KiB. A blocking `send` or `write` sends all its bytes, waiting for room as often as it needs; non-blocking it sends what fits and fails with `EAGAIN` when not one byte does; a signal after some bytes went returns their count. The kernel moves at most 2048 bytes at a time, so a `read` returns at most 2048 bytes, however large its buffer, and the bytes of one call may be interleaved with another writer's on the same socket (there are no message boundaries and no atomic write size). `read` returns what is queued and 0 once nothing more can come. After the peer closed, the bytes it sent are still read, then 0; a write fails with `EPIPE` and raises `SIGPIPE` unless `MSG_NOSIGNAL`. `shutdown(SHUT_WR)` makes the peer read to the end of the stream, `shutdown(SHUT_RD)` makes the peer's writes `EPIPE`, and queued bytes stay readable. `send`, `sendto` (with an address: `EISCONN`), `recv` and `recvfrom` (which stores no sender address: the address comes back empty, as with TCP) take only `MSG_DONTWAIT` and `MSG_NOSIGNAL`. `send`, `recv` and `shutdown` on a socket that is not connected, a listener included, fail with `ENOTCONN`, as does `getpeername`.
- **Options:** `getsockopt(SO_PEERCRED)` gives the process ID of whoever made the peer, which stays after it has exited: the process that called `socketpair` for both ends, the connecting process for an accepted connection, and the process that called `listen` for a client; and the effective user and group that process had at that call (a copy, so a later `setuid` or `feather_restrict` does not reach it). An end of a `socketpair` reports 0xFFFFFFFF for both: a pair says nothing about who holds the other end. `SO_PEERCRED_FEATHER` stores the whole copy as `feather_peer_credentials` (`featheros/security.h`). `SO_ERROR` reads 0. `SO_RCVTIMEO` and everything else are `ENOPROTOOPT`.
- **`poll`:** a listener is readable with a connection waiting. A connected socket is readable with bytes queued or at the end of the stream, writable with 4 KiB of room in the peer's ring (or when a send would fail at once), and reports `POLLHUP` once the peer has closed or both directions are shut down, and `POLLERR` with it since a send would fail; a half-closed socket is neither. An unconnected socket reports `POLLHUP`.
- **Limits:** a connected endpoint takes a 64 KiB ring from the kernel heap, and at most 512 rings exist system-wide (256 connections or socketpairs, 32 MiB), after which `socketpair` and `connect` fail with `ENOBUFS`, and with `ENOMEM` when the heap has no room. An unconnected socket costs about 3.5 KiB. Descriptor limits apply as for any descriptor.
- **Passing descriptors (`SCM_RIGHTS`):** `sendmsg` carries at most one control message, `SOL_SOCKET`/`SCM_RIGHTS`, of 1 to 8 descriptors (`MSG_CMSG_CLOEXEC` marks the ones `recvmsg` installs close-on-exec); a second `SCM_RIGHTS`, any other level or type, a malformed or over-long control message and more than 8 descriptors are `EINVAL`, and so are descriptors with no bytes to carry them (the `iovec` entries are all empty), a local socket (`EINVAL`: it could end up holding itself) and `/dev/fb0` (one owner, never shared). Any other descriptor can be sent: files, pipe ends, terminals, `/dev/mouse`, IP sockets and memory objects. A bad descriptor is `EBADF`, and nothing is sent. The files travel with the first byte of the message, and a send of bytes that has to be split (a full ring, `MSG_DONTWAIT` partial) delivers them with the first piece only. A read returns bytes up to, not including, the first byte of the next message that carries descriptors, so two such messages are never merged and one `recvmsg` delivers at most one message's descriptors; plain bytes after a carrying message come with it. The receiver gets them in the order sent at the lowest free descriptors; those that do not fit the control buffer (`CMSG_SPACE` of the count), the descriptor table or the 8 maximum are closed and `MSG_CTRUNC` is set, as it is for a `recvmsg` with no control buffer; `read`, `recv` and `recvfrom` close them silently. While a descriptor is in flight it is a reference of its own: the sender may close its descriptor, or exit, and a pipe's write end keeps the pipe open, a disk file stays in use (it cannot be removed or opened for writing, and its mount cannot be unmounted or ejected) and a memory object keeps its pages, until the receiver gets it or the queue is destroyed (the receiving socket closing, even with the file queued, or its process exiting, ends it). In flight, a file is not counted against any process's descriptor limit; at most 4096 are in flight system-wide (8 in each of 32 queued messages per socket, over all 256 connections), and a send past that fails with `ETOOMANYREFS` before sending anything. A receiver that is killed while it waits has taken nothing: the files stay queued until its socket closes.
- **Missing:** datagram and sequenced-packet local sockets, socket files in the filesystems, credentials beyond the process ID, `SO_RCVTIMEO`, `MSG_PEEK`, `SCM_CREDENTIALS` and any control message but `SCM_RIGHTS`.

### `poll.h`

`poll` with Linux's `struct pollfd` and `POLLIN`, `POLLOUT`, `POLLERR`, `POLLHUP` and `POLLNVAL`, for at most as many descriptors as the soft `RLIMIT_NOFILE` limit (more fail with `EINVAL`, as on Linux); a negative timeout waits until one is ready, and a signal ends the wait with `EINTR`. Files are always ready; pipes, sockets and the console report as described in [development.md](development.md). Console input counts as soon as a key is waiting, so a canonical read may still wait for the end of the line. `select`, `ppoll` and `epoll` are not provided.

### `netdb.h`

`getaddrinfo`, `freeaddrinfo`, `getnameinfo` and `gai_strerror`, with Linux's `AI_*` and `NI_*` flags and `EAI_*` codes and glibc's messages.
- **Hosts:** a numeric IPv4 or IPv6 address of the asked family (another family gives `EAI_ADDRFAMILY`); no node, meaning the loopback addresses, or the wildcard ones with `AI_PASSIVE`; names that `/etc/hosts` (`_PATH_HOSTS`) lists with addresses of the asked family; then `localhost` and names under it, which are the loopback addresses (RFC 6761); and other names, looked up over DNS. A name of only digits and dots is refused with `EAI_NONAME` rather than looked up, as is any non-numeric host with `AI_NUMERICHOST`.
- **`/etc/hosts`:** the file starts as the initramfs's copy and can be changed until the next boot. Each line is an address and its names, the canonical one first, with `#` starting a comment; names compare without regard to case, and a final dot is ignored. A lookup takes every matching address of the family in the file's order, so a name listed only with IPv6 still goes to DNS for `AF_INET`. Lines with a bad address or no name are skipped, as are names past the eighth on a line and files over 64 KiB.
- **Lookups:** A records for `AF_INET`, AAAA records for `AF_INET6`, both for `AF_UNSPEC`, with IPv4 addresses first. The resolver asks the name servers in order over UDP, waiting 2 seconds in all for each, however many stray datagrams reach the query's port, and going round them twice, and follows CNAMEs that the server answers with. An answer with the truncation bit set is asked again of the same server over TCP (RFC 7766), one connection per query, with the same timeout for each read; connecting itself can take as long as TCP's SYN retries. If that fails too, the next server is asked.
- **`/etc/resolv.conf`** (`_PATH_RESCONF`, in `netdb.h` rather than glibc's `resolv.h`): read at every lookup. `nameserver address` lines, with an optional `#port` as `net dns` takes it, name up to 3 servers that replace the kernel's; without any, the resolver asks the ones from `featheros_network_settings`, which DHCP, router advertisements and `net dns` set. `options timeout:n` (seconds per answer, 1-30) and `attempts:n` (rounds, 1-5) apply to either list. Lines starting with `#` or `;`, other keywords and options, and malformed lines are ignored, as are files over 16 KiB. The shipped file sets only the defaults. A missing name gives `EAI_NONAME`, a name without addresses `EAI_NODATA`, and no answer or no name server `EAI_AGAIN`. At most 8 addresses of each type are kept.
- **Services:** only port numbers, since there is no services database; a name gives `EAI_SERVICE`, or `EAI_NONAME` with `AI_NUMERICSERV`.
- **Results:** one entry per address and socket type, `SOCK_STREAM` and `SOCK_DGRAM` when `ai_socktype` is 0, with `IPPROTO_TCP` or `IPPROTO_UDP` unless `ai_protocol` says otherwise. `AI_CANONNAME` puts the canonical name from `/etc/hosts`, or otherwise the node, into the first entry's `ai_canonname`. `AI_V4MAPPED`, `AI_ALL` and `AI_ADDRCONFIG` are accepted and have no effect.
- **`getnameinfo`:** takes a `sockaddr_in` or `sockaddr_in6` (another family or a shorter length gives `EAI_FAMILY`) and fills whichever of `host` and `service` has room; with neither, it fails with `EAI_NONAME`. The host is the canonical name of the first `/etc/hosts` line with the address, or else the name in the address's PTR record under `in-addr.arpa` or `ip6.arpa`, asked of the same name servers as `getaddrinfo`, CNAMEs followed. Without a name, the host is the address as `inet_ntop` writes it, or `EAI_NONAME` with `NI_NAMEREQD`; as in glibc, a lookup that no name server answered fails with `EAI_AGAIN` instead. `NI_NUMERICHOST` skips the lookup. A PTR name with characters other than letters, digits, `-` and `_` counts as none. The service is always the port number, so `NI_NUMERICSERV` and `NI_DGRAM` change nothing, and neither does `NI_NOFQDN`, since there is no local domain. A result that does not fit gives `EAI_OVERFLOW`. `sin6_scope_id` is never written as a `%zone`, and an IPv4-mapped address is looked up under `ip6.arpa`.
- **Missing:** EDNS (so UDP answers stay within 512 bytes), search domains (`search`, `domain` and `options ndots:` are ignored), `RES_OPTIONS`, a services database (`getservbyname`), and the obsolete `gethostbyname` and `gethostbyaddr` families.

### `pwd.h`, `grp.h`

`getpwnam`, `getpwuid`, `getgrnam` and `getgrgid` read `/etc/passwd` (`name:x:uid:gid:full name:home:shell`) and `/etc/group` (`name:x:gid:member,member`) at every call, open for the read only, and return storage that the next call of any of the four overwrites (not thread-safe, as POSIX allows); they give `NULL` without setting `errno` when the file is missing or unreadable or has no such line. `pw_passwd` and `gr_passwd` are `"x"`; the hash is in `/etc/shadow`, which these functions never read. Only the first 64 lines are read, a line of at most 255 bytes, names are `[a-z_][a-z0-9_-]{0,30}`, and a malformed line is passed over. There are no `_r` variants, no `getpwent` or `getgrent` and no `getgrouplist`. `getlogin` still does not read the file. The parsing is `src/user/auth/accounts.cpp`, which the libc compiles; `id`, `whoami` and `ls -l` print the names and fall back to numbers where there is no file. `chown` takes numbers only.

### `featheros.h`

FeatherOS calls with no POSIX equivalent:
- **`featheros_read_line(prompt, buffer, size)`** reads one console line with editing, and returns its length without the newline. It shows the prompt again after Ctrl+C discards a half-typed line, which printing a prompt and calling `fgets` cannot do. The shell, `calc` and `upper` use it. It flushes `stdout` first, but does not see input already buffered in `stdin`.
- **`featheros_arguments_page()`** returns the read-only page where the kernel placed the arguments and environment. `aslr` uses it to show that the page moves between runs.
- **`featheros_argument_count()`** and **`featheros_argument_values()`** return the `argc` and `argv` that `main` receives, for code that does not see `main`'s parameters: a Swift program's top-level code.
- **`featheros_open`, `featheros_openat`, `featheros_fcntl`** and **`featheros_ioctl`** are `open`, `openat`, `fcntl` and `ioctl` with fixed parameters: a `mode_t` mode (Swift's `open(path, flags)` passes 0, so with `O_CREAT` it creates a file with no permissions, as Glibc's overlay does), an `intptr_t` argument for `fcntl` and a pointer for `ioctl`. Swift does not import variadic C functions, so `FeatherSupport` calls these.
- **`featheros_format(buffer, size, format, arguments, count)`** is `snprintf` with its arguments in an array of `struct featheros_format_argument`, each tagged `FEATHEROS_FORMAT_SIGNED`, `_UNSIGNED`, `_DOUBLE`, `_STRING` or `_POINTER`, through the same engine as `printf`. An integer of either type suits `d i u o x X c` and `*`, and keeps all 64 bits unless `hh` or `h` asks for fewer, so `%d` prints any `Int`; a double suits the floating-point conversions whatever the length modifier, a string `%s` and a pointer `%p`. A conversion whose argument is missing or of another type is written as it appears in `format` and still takes its argument, so the ones after it keep theirs. `String(format:)` in `FeatherSupport` uses it.
- **`featheros_network_settings(new_settings, old_settings, changes)`** reads and changes the network interface's settings in a `struct featheros_network`: the MAC, the IPv4 address, prefix length and gateway (all zero until DHCP or `net ipv4` sets them), the IPv6 link-local and global addresses and router, and up to `FEATHEROS_NAME_SERVERS` name servers as `sockaddr_in` or `sockaddr_in6` in `sockaddr_storage`. It stores the current settings in `old_settings` unless that is null, then applies the parts of `new_settings` that `changes` names: `FEATHEROS_NETWORK_IPV4`, `FEATHEROS_NETWORK_NAME_SERVERS` and `FEATHEROS_NETWORK_LINK`; a name server's port 0 means 53. The name servers set this way come first, then one a router advertised. IPv6 cannot be changed. `link_up` 0 with `FEATHEROS_NETWORK_LINK` takes the link down: the device is reset, the IPv4 and IPv6 addresses, the router's name server and the neighbor caches are dropped, TCP connections to anything but `127.0.0.0/8` and `::1` end with `ENETDOWN`, and sends and connects to anything else fail with `ENETDOWN` while loopback keeps working. `link_up` 1 starts the device and IPv6 autoconfiguration again; IPv4 waits for DHCP (`dhcp -r`) or `net ipv4`. Errors: `ENETUNREACH` without a network device, `EINVAL`, `EAFNOSUPPORT`, `ENETDOWN` for IPv4 while the link is down, `EIO` when the device does not start. `dhcp`, `net` and `getaddrinfo` use it.

### `featheros/input.h`

Pointer input from `/dev/mouse`, in the layout and with the values of Linux's evdev on 64-bit targets: `struct input_event` (`tv_sec`, `tv_usec`, `type`, `code`, `value`; 24 bytes), `EV_SYN`, `EV_KEY`, `EV_REL`, `EV_ABS`, `SYN_REPORT`, `SYN_DROPPED`, `REL_X`, `REL_Y`, `REL_HWHEEL`, `REL_WHEEL`, `ABS_X`, `ABS_Y` and `BTN_MOUSE`/`BTN_LEFT` (0x110) through `BTN_TASK` (0x117). There are no ioctls (`EVIOC*`), no `/dev/input/eventN`, and no keyboard events.
- **Reading:** `/dev/mouse` merges every pointer device. `read` returns whole events only, as many as fit and are queued, so a buffer below `sizeof(struct input_event)` (even 0) fails with `EINVAL`. With nothing queued it blocks (a signal ends the wait with `EINTR`), or fails with `EAGAIN` for `O_NONBLOCK`. `poll` reports `POLLIN` while events are queued for that open file. Each open file has its own cursor and starts at the current end, so it sees only events from the time it opened; `dup` and `fork` share one.
- **Reports:** a device's report is a few `EV_KEY` events for the buttons that changed (1 down, 0 up), then `EV_REL` for X, Y, wheel and horizontal wheel when non-zero, then `EV_SYN`/`SYN_REPORT`. A device with absolute axes (QEMU's `usb-tablet`) sends `EV_ABS` first: `ABS_X` and `ABS_Y`, both in its first report and afterwards only the one that changed. A report that changes nothing gives no events. Readers see reports whole and in order. A mouse that is unplugged releases its held buttons first. The time is the monotonic uptime.
- **Absolute range:** `ABS_X` and `ABS_Y` are always 0 to 32767, whatever range the device reports (the kernel scales and clamps them; there is no per-device range and no ioctl (`EVIOCGABS`) to ask for it, unlike on Linux). A device with both relative and absolute axes sends both kinds. An absolute axis whose logical maximum is not above its minimum is ignored.
- **Overflow:** the queue holds 256 events. A reader that fell further behind first gets one `SYN_DROPPED` and then continues at the oldest report still queued.
- **Left out:** `write` is accepted and discarded, seeking fails with `ESPIPE`, and a mouse sends no wheel events while the kernel uses its boot protocol (the default; see `usbhid=report` in [development.md](development.md)).

### `featheros/disk.h`

- **`eject(disk)`** takes a removable disk's name, `"sda"` or `"/dev/sda"` (bare names, no block nodes), unmounts every mount of its volumes, flushes the drive and stops it (START STOP UNIT), so it can be unplugged; syscall 74. It returns 0 or -1 with `errno`: `ENOENT` for an unknown or unplugged disk, `ENOTSUP` for one that is not removable (`vda`), `EBUSY` while a file on any of the disk's mounts is open, a working directory is inside one, or another mount point lies inside one (nothing is unmounted then: the mounts go all together or not at all; two volumes of one disk mounted one inside the other need an `umount` of the inner one first), `EIO` if a sync or the final flush failed (the mounts already unmounted stay so and the drive is not stopped), `EINVAL` for a null or over-long name. Ejecting a disk that is already ejected returns 0 and sends nothing. Afterwards the disk's I/O fails, `/proc/partitions` shows `ejected` on its line (until it is unplugged), its volumes are no longer listed and `mount` of one fails with `ENXIO`. Part of FeatherOS, not POSIX; the `eject` program wraps it.

### `featheros/security.h`

`struct feather_credentials` (the effective `user` and `group`, the `real_*` and `saved_*` ids, `group_count` and up to four `groups`, `file_mask`, `rights`, `flags` and `view_count`; 64 bytes), `feather_credentials(&c)` to read the caller's own, `feather_restrict(rights)` to keep only the rights that are also in the argument (for good: not even `seteuid(0)` brings one back, and `feather_restrict(FEATHER_RIGHTS_ALL)` changes nothing), `feather_peer(fd, &p)` for a connected local socket (a `struct feather_peer_credentials`, 32 bytes: `process`, `rights`, `user` and `group` effective, `real_user`, `flags`; a copy of what the process that made the other end had when it called `connect`, `listen` or `socketpair`, so it names that process and not whoever holds the end now; `ENOTCONN` for a socket that is not connected, `ENOTSOCK` for another descriptor, `ENOPROTOOPT` for an IP socket), and the constants `FEATHER_RIGHT_IDENTITY`, `_ELEVATE`, `_SIGNAL`, `_MOUNT`, `_NET_ADMIN`, `_NET_CLIENT`, `_NET_SERVER`, `_TIME`, `_POWER`, `_SEAT`, `_SERVICE`, `_IPC`, `FEATHER_RIGHTS_ALL`, `FEATHER_CREDENTIAL_CONFINED`, `FEATHER_CREDENTIAL_PAIR` and `FEATHER_CREDENTIAL_SETID`. `rights` is what checks see now: while the effective uid is not 0, only the rights the process keeps by its base. `/proc/<pid>/status` shows the same: `Uid`, `Gid` (real, effective, saved, tab separated), `Groups`, `Rights` (hex), `Confined` and `SetId` (1 for a process that began as a set-id program).

### C++ support

The runtime hooks `__cxa_atexit`, `__cxa_guard_acquire`/`release`/`abort`, `__cxa_pure_virtual` and `__dso_handle` are provided. So are `operator new` and `operator delete`, in their plain, array, sized, aligned and `nothrow` forms (`std::align_val_t` from FeatherOS's `<new>`). They are built on `malloc` and `posix_memalign`; a failed `new` aborts and a failed `nothrow` one returns null. Programs are built with `-fno-exceptions -fno-rtti` against FeatherOS's own C++ standard library (see "C++ Standard Library" in `development.md`), whose abort hook `std::__detail::LibraryAbort` is defined here. The Swift runtimes are compiled over the same headers.

## Left out on purpose

These need kernel features that do not exist yet. Each one is planned in [roadmap.md](roadmap.md) or listed in [ideas.md](ideas.md).

| Missing | Why | Planned |
| --- | --- | --- |
| `SA_SIGINFO`, `sigsuspend`, `alarm`, real-time signals | Handlers get only the signal number; no timers send signals | Not scheduled |
| `fork`, `exec*` | Processes start with `Spawn`; `fork` needs copy-on-write | M11, if adopted |
| C11 `threads.h`, read-write locks, barriers | Not needed by any program yet | Not scheduled |
| `mprotect`, `mremap`, file-backed `mmap`, `MAP_FIXED`, `PROT_EXEC` | `mmap` and `munmap` cover anonymous and memory-object mappings, populated and non-executable only | [roadmap.md](roadmap.md) |
| `locale.h`, `wchar.h`, multibyte functions but `uchar.h`'s | ASCII and the `"C"` locale only; `uchar.h` converts UTF-8 | Not scheduled |
| Time zones | Everything is UTC | Not scheduled |
| `fchmod`, `fchown`, `getpwent`, enforcement of owners and modes, names in `chown` | The ids and rights are in the kernel (`getuid` and the `set*id` calls work); ext2, ext3 and ext4 store owners and modes and `chmod`, `chown`, `lchown` and `umask` change them, but nothing checks them yet | `docs/plans/rights.md` |
| `select` | `poll` does the same job | Not scheduled |
| Dynamic linking, `dlopen` | Static PIEs only | [ideas.md](ideas.md) |
