title: C library (POSIX subset)
lede: FeatherOS has its own C library. It follows POSIX where it can, and says where it does not.
chips: libc, POSIX, headers, docs/posix.md

The C library is written from scratch in `src/libc/` and linked statically into every program. The reference is `docs/posix.md` in the repository: every header, every function, how it differs from POSIX and what is missing. This page lists what an app developer reaches for first.

## Headers

Declared in `src/libc/include/`:

- **I/O:** `stdio.h` (`FILE`, `fopen`, `printf` family, `fgets`, `snprintf`), `unistd.h` (`read`, `write`, `getopt`, `pipe`, `chdir`), `fcntl.h` (`open`, `fcntl`), `dirent.h`, `sys/stat.h`, `poll.h`, `sys/select.h` (`fd_set` of 64).
- **Processes:** `spawn.h` (`posix_spawn` and its attributes, including `posix_spawnattr_setpagelimit_np`), `sys/wait.h`, `signal.h`, `pthread.h`, `sched.h`.
- **Memory and system:** `stdlib.h`, `string.h`, `sys/mman.h` (`mmap` for anonymous memory and memory objects only), `sys/resource.h`, `time.h`, `sys/random.h` (`getrandom`, at most 4096 bytes).
- **Network:** `sys/socket.h`, `netinet/`, `arpa/`, `netdb.h` (`getaddrinfo`).
- **Terminal:** `termios.h`, `sys/ioctl.h`.
- **Text:** `ctype.h`, `locale.h` (the C locale only), `regex.h`, `langinfo.h`.
- **FeatherOS:** `featheros/*.h` (`framebuffer.h`, `input.h`, `audio.h`, `disk.h`, `security.h`), for programs that use the devices or rights directly.

C++ headers are in `src/libcxx/include/`: the containers, `<string>`, `<algorithm>`, `<memory>`, `<functional>`, `<thread>`, `<chrono>`, `<filesystem>` (POSIX paths only), `<iostream>` (narrow characters only). `<ranges>` does not exist and `<regex>` is limited.

## What is different

- No `fork`, no `exec*`: both return `ENOSYS`. Use `posix_spawn` ([Processes and pipes](topic:proc)).
- `getopt` exists, `getopt_long` does not.
- `popen`, `pclose` and `system` exist (at most 32 open); `docs/posix.md` contradicts itself on this, and the section "Added by the userland audit" is the later one.
- No `wchar.h`, no `mprotect`; `mmap` cannot map a file.
- Files have no holes; a seek past the end fails with `EINVAL`.
- Locale: the C locale only.
- `exit` runs `atexit` handlers and static destructors, flushes stdio, passes the low 8 bits of the status.
- Limits: 256 descriptors, 1023-character paths, 16 children ([Memory, page limits, files](topic:limits)).

> **Note** When a POSIX call is missing, add it to `src/libc/` and record it in `docs/posix.md`. A program on the device cannot add to the library of the SDK it was built against; the toolchain disk carries the headers and `libfeatheros_c.a` of the image it was made with.

## Where to look

- Every function with its differences: `docs/posix.md`.
- The system calls under the library: [System calls](topic:syscalls).
- Limits as numbers: `docs/limits.md`.
