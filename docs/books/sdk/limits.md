title: Memory, page limits, files
lede: Every process has a page limit, and the compiler is the program that hits it first.
chips: pages, withpages, /tmp, /opt/work

FeatherOS counts memory in 4 KiB pages per process. A program that needs more than its limit fails; the machine is not affected. This page lists the limits an app developer meets.

## Your program

- **Memory:** 16384 pages (64 MiB) by default. A parent may ask for up to 262144 pages (1 GiB) with `posix_spawnattr_setpagelimit_np`, and only a process with the Identity or Pages right may do so. The limit counts pages that are mapped and resident.
- **Files:** 256 open descriptors by default. A path is at most 1023 characters, a name 255.
- **Children:** at most 16 at once (`RLIMIT_NPROC`); a process with the Identity right may raise it to 128. `fork` and `exec` do not exist (`ENOSYS`); use `posix_spawn` ([Processes and pipes](topic:proc)).
- **Command line and environment:** 16383 characters and 128 words; 16 KiB and 128 variables.
- **Pipes:** 4 KiB buffer, `PIPE_BUF` 512. `select` handles descriptors below 64.

`/proc/<pid>/status` shows `Pages` (the mapped size) and `PeakPages` (the high-water mark). `withpages` runs a program under a given limit and prints its high-water mark:

```shell
withpages 30000 clang -c big.c
```

## Disk space

- `/tmp` is a 4 MiB RAM file system. Build output, module caches and anything large go to `/opt/work`, which is on the ext4 tools volume (3072 MiB on a `DEV_STICK=1` stick).
- Files have no holes: a seek past the end of a file fails with `EINVAL`.
- A read or write on a regular file moves at most 64 KiB per call to the kernel; `fread` and `fwrite` loop over it.
- The editor opens files up to 4 MiB that are UTF-8 without NUL bytes.

## The tools

The compilers are programs too, and they are large. Each tool in `/opt/dev` is a launcher that starts the real binary with a fixed page limit:

- `clang`, `c++`: 65536 pages (256 MiB).
- `ld.lld`, `ld`: 98304 pages (384 MiB).
- `swiftc`, `swift-frontend`: 98304 pages.

Measured peaks, x86-64 (pages):

- A small C file: about 24,000 to compile, about 15,500 to link.
- A C++ file with `<vector>`, `<string>`, `<map>` at `-O1`: about 27,000 to compile, about 16,000 to link.
- A toolkit window app in C++ at `-O1`: about 30,400 to compile, about 27,900 to link.
- A Swift console program: about 30,000 to compile and link (the limit holds 49,152 to 98,304).
- A Swift window app through the toolkit: about 67,300 to compile and 70,900 to link. This is why `first-window` warns about minutes of compile time; see [Your first window](topic:first-window).

> **Warning** Children of `make` and `ninja` start with the default 16384 pages, not the limit of their parent. Call the tools by their `/opt/dev` names (`c++`, `cc`, `swiftc`), which set the limit; a rule that runs a binary from `/opt/bin` directly needs `withpages 70000` in front of it.

Compile times are for QEMU without hardware acceleration: a small C file takes seconds, a 2000-function file about 45 s, a toolkit window app minutes, a Swift window app a few minutes more. The first CMake configure also takes minutes, because it compiles test programs.

## Typical errors

- A compile or link that stops with an out-of-memory error: the file or a template instantiation is large. Split the file, use `-O0`, or give the tool more pages with `withpages`.
- A program of your own that needs more than 64 MiB: its parent must start it with `posix_spawnattr_setpagelimit_np`.
- `No space left on device` on `/tmp`: move the work to `/opt/work`.
- `EINVAL` from `make` when a recipe has a nested quote: see [Project layout and building](topic:project).
- `rm` has no `-r`: a `clean` rule in a Makefile has to remove files one by one.

> **Note** The full list of limits is `docs/limits.md` in the repository; this page covers only what an app developer meets.
