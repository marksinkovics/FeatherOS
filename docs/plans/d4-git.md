# D4: git, local only (spike result, 2026-12-23)

Goal: `git init|add|commit|log|status|diff|branch|checkout` on the device, no network. Step 1 (zlib) is built; this is step 2, a feasibility spike on evidence from the sources.

## Step 1: zlib (done)

zlib v1.3.1, unpatched, in `deps/zlib` (`ZLIB_TAG` in `build.sh`). `./build.sh --arch <arch> zlib` runs `tools/zlib/build_zlib.sh`: `libz.a` (about 124 KiB per arch) in `build/<arch>/zlib/`, copied into the SDK with `zlib.h` and `zconf.h` and onto the toolchain disk; `build/<arch>/ztest` (`src/user/ztest.cpp`). `ZLIB_TEST=ON`, matrix 740/741, `tools/smoke/cases/zlib.py`. The libc needed nothing new (`-DZ_HAVE_UNISTD_H` for `gzopen`).

## Step 2: findings

Pinned candidate: git v2.56.1, shallow in `deps/git` (74 MiB with `.git`; 374 top-level and builtin `.c` files, about 340k lines in the core directories). Script: `tools/git/git_syntax_check.sh <arch>` (gcc `-fsyntax-only` with our libc headers and the Makefile's `NO_*` knobs: `NO_MMAP`, `NO_ICONV`, `NO_GETTEXT`, `NO_OPENSSL`, `NO_CURL`, `NO_EXPAT`, `NO_STRLCPY`, `NO_MEMMEM`, `NO_STRCASESTR`, `HAVE_STRINGS_H`). Generated headers come from the host `make command-list.h config-list.h hook-list.h version-def.h GIT-VERSION-FILE`.

Result, identical on x86-64 and AArch64: 411 files checked (top level, `builtin/`, `refs/`, `xdiff/`, `ewah/`, `reftable/`, `trace2/`, `sha1dc/`; the network programs, test helpers and `daemon` left out), **22 with errors, all libc gaps**; objects at `-O2` sum to about 3.4 MiB text, 0.07 MiB data, 0.4 MiB bss, so a linked `git` is about 3 MiB (well under the default 64 MiB page limit).

| Group | Files | Names | Fix |
| --- | --- | --- | --- |
| Missing headers (shimmed empty in the spike) | all | `utime.h`, `libgen.h`, `paths.h`, `syslog.h`, `sys/param.h`, `sys/select.h`, `netinet/tcp.h` | libc headers, or `-include` shim |
| `basename`, `dirname` | 11 | `libgen.h` | libc (R4) |
| `utime`, `struct utimbuf` | 5 | copy.c, object-file.c, pack-objects.c, commit-graph.c | libc `utime`, or `utimensat` (no `utimensat` either) |
| `setitimer`, `ITIMER_REAL`, `struct itimerval` | 2 | progress.c | libc, or patch progress.c to skip the timer (progress stays off without a terminal) |
| `getpagesize`, `freopen` | 4 | | libc |
| `getpass`, `execl`, `execlp` | 3 | terminal.c, run-command.c | patch (credential prompt, exec paths) |
| `EPROTOTYPE`, `ECONNABORTED`, `SO_KEEPALIVE` | 3 | trace2 DST, connect.c, credential-cache | network only; `errno.h` and `sys/socket.h` constants, or skip those files |
| `REG_STARTEND` | 397 (an `#error` in `git-compat-util.h`) | | build with `NO_REGEX=NeedsStartEnd` (git's `compat/regex`, needs a one-line `mbsupport.h` stub) or add `REG_STARTEND` to our `regexec` |

Not found by a syntax check, from reading the sources:

- **fork and exec.** `start_command` (run-command.c:787) `fork`s, then `execve`s in the child; `fork`, `execve`, `execv`, `execvp` fail with `ENOSYS` here. Git has a second, spawn-based branch for Windows (`mingw_spawnvpe`, `#ifdef GIT_WINDOWS_NATIVE`): a FeatherOS branch beside it, with `posix_spawn` and the file actions (`adddup2`, `addclose`, `addopen`; 8 per spawn is enough for stdin, stdout, stderr and the notify pipe) replaces the 160-line fork block. `start_async` (run-command.c:1209) uses a thread unless `NO_PTHREADS`; we have pthreads, so leave it on. Other `fork` calls (`setup.c:2218` fsmonitor daemon, `transport-helper.c`) are not local operations. `git <builtin>` runs in process; external commands matter only for hooks, the editor, the pager and `git gc --auto` after a commit (`gc.auto=0` in the system config, or the spawn branch).
- **mmap.** Not available for files. `NO_MMAP` makes git read the file into memory (`compat/mmap.c`, with `pread`): index, packs and loose objects work, with the cost of the copy. A 1 GiB pack limit is the process limit instead.
- **Locking.** Git uses lock files (`O_EXCL` plus `rename`), not `flock`; `fcntl` record locks always succeed, which is harmless for one user.
- **Others in use:** `pread` (present), `rename` over an existing file, `symlink` (`core.symlinks=false` is the fallback), `fchmod` and `chmod`, `getpwuid`, `setlocale`, `fsync`, `realpath`, `getcwd`, `readdir`, `pipe`, `dup2`, `waitpid`, `getrlimit`: all declared; `fnmatch` is not (git has its own `wildmatch`). `iconv` is optional (`NO_ICONV`: UTF-8 only, re-encoding off). `mkdirat`, `fseeko`, `ftello`, `getdelim` are not declared, yet produced no error in the checked files.
- **Build.** The Makefile cannot run on the device and needs no configure step. A `tools/git/build_git.sh` like `build_ninja.sh` compiles the object list (about 400 files, `LIB_OBJS`, `BUILTIN_OBJS`, `xdiff`, `reftable`, `sha1dc`, `compat/mmap.c`, `compat/regex` if used) with `<arch>-elf-gcc` against the SDK; a checked-in list generated once from `make -pn` avoids parsing the Makefile. The generated headers come from the host `make`, as above. Compile time was not measured.
- **Patch size.** `tools/git/git.patch`: run-command.c (spawn branch), terminal.c, progress.c if no libc timer, `compat/` stubs; under 300 lines. Everything else is libc: `basename`, `dirname`, `utime`, `getpagesize`, `freopen`, `setitimer` or none, headers.

## G1 result (2026-12-23)

The libc gaps are closed (`docs/posix.md`, "Added for git"): `libgen.h`, `utime.h`, `paths.h`, `syslog.h`, `sys/param.h`, `sys/select.h`, `basename`, `dirname`, `utime` and `utimes` (`ENOSYS`: no kernel call sets file times), `setitimer` and `getitimer` (disarmed, nothing fires; `progress.c` compiles and shows no timer ticks), `getpagesize`, `freopen`, `getpass`, `execl*`, `REG_STARTEND` in `regexec`, `EPROTOTYPE`, `ECONNABORTED`, `SO_KEEPALIVE`. `tools/git/git_syntax_check.sh` on the fetched v2.56.1: 411 files, **0 with errors on both architectures** (was 22 of 411; the zlib header comes from `deps/zlib`). Only `netinet/tcp.h` is still shimmed empty, as no checked file needs its contents. `getpass` and `execl*` compile, so the patch list below no longer needs `terminal.c` or `progress.c`; `utime` failing means `git` prints a warning where it sets a file time (`copy.c` for `git clone` of local files, `commit-graph`, `pack-objects`).

## G2 remaining work (build not started)

- `tools/git/build_git.sh` and a `./build.sh --arch <arch> git` action: fetch `deps/git` (`git clone --depth 1 --branch v2.56.1`), run the host `make command-list.h config-list.h hook-list.h version-def.h GIT-VERSION-FILE`, compile the 411-file object list (checked in, generated once from `make -pn`) with `<arch>-elf-gcc` against the SDK and the `NO_*` defines of the syntax-check script, link with `libz.a`; about 3.4 MiB text, 0.07 MiB data, 0.4 MiB bss at `-O2`. Compile time not measured.
- `tools/git/git.patch` (under 300 lines): run-command.c only is essential. In `start_command` (line 787) a `#ifdef FEATHEROS` branch beside the `GIT_WINDOWS_NATIVE` one replaces the `fork` block with `posix_spawn_file_actions_adddup2`/`addclose` for stdin, stdout, stderr and the notify pipe (8 actions per spawn are enough), `posix_spawnp` with the command's `argv` and `environ` (`cmd->env` merged as `prep_childenv` does), the error and `cmd->no_stdin` cases mapped to the same `failed_errno` path, and `wait_or_whine` unchanged. A `chdir` request (`cmd->dir`) uses `posix_spawnattr_setdirectory_np`. `start_async` stays on pthreads.
- Unmeasured: `git init` and `git --version` on the device (the G2 checkpoint), `utime` warnings, `NO_MMAP` memory use on a large pack.

## Effort stages

1. **G1 libc gaps** (R4 lane): `libgen.h`, `utime`, `getpagesize`, `freopen`, `sys/param.h`, `sys/select.h`, `paths.h`, `REG_STARTEND`; host and QEMU libc tests. Small.
2. **G2 build**: `tools/git/build_git.sh`, `deps/git` fetch action `./build.sh --arch <arch> git`, `git.patch`; link; `git --version` on the toolchain disk. Medium.
3. **G3 spawn**: the `posix_spawn` branch of `start_command`; hooks and `git -c` aliases run through `/system/shell -c`; `git init`, `add`, `commit`, `log`. Medium, the risky part.
4. **G4 smoke**: `GIT_TEST` case, matrix 742/743: init, add, commit, log, status, diff, branch, checkout on a writable ext volume; check the index, loose objects (zlib), `.git` permissions, `core.filemode`. Medium.
5. **G5 later**: pack files from `git gc` (`pack-objects` threads, `NO_MMAP` memory), `git clone` of a local path (`upload-pack` via spawn, so G3 covers it).

## Risks

- A syntax check proves declarations only: linked-but-`ENOSYS` calls (`fork`, `execv*`, `mprotect`) and file semantics (rename over, mode bits, `lstat` times, `O_EXCL`, `readdir` order) show at run time. The index and lock-file code is the likeliest to hit a file system gap.
- Memory: `NO_MMAP` reads whole packs; the 64 MiB default page limit may need `posix_spawnattr_setpagelimit_np` for `git gc` and large repositories.
- Git is GPL-2.0 and large; it joins ninja and zlib as an imported tool, pinned in `deps/`, patched by file (owner decision 1). No upstream git in the image by default.
- The tag moves: v2.56.1 now; git 3.0 will require Rust, so stay on 2.x (pin, do not track).

## Recommendation

**Go.** Only 22 of 411 core files fail, all on libc gaps or on code replaceable by a patch, none on a missing kernel feature; the one structural item (`fork` and `exec` in `run-command.c`) has a spawn-based precedent inside git itself. Order: G1 and G2 first (a `git --version` and `git init` run is the checkpoint), then G3 and G4.
