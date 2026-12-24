# Dev UX: the toolchain from a plain shell

Goal: type `cc hello.c -o hello`, not `withpages 65536 /opt/bin/clang @rsp`. Smoke: `DEV_UX_TEST=ON`
(`tools/smoke/cases/devux.py`, matrix 760/761).

## Commands (toolchain disk mounted at /opt)

`cc`, `c++`, `clang`, `clang++`, `ld.lld` (also `ld`), `ar` (`llvm-ar`), `llvm-mc`, `ninja`, `swiftc`
(`swift-frontend` when present), and the binary utilities `nm`, `objdump`, `objcopy`, `strip`, `ranlib`, `size`, `readelf` (also `readobj`), `symbolizer`, `addr2line`, `c++filt` (also `cxxfilt`), each also by its `llvm-` name (`BINTOOLS_TEST=ON`, `tools/smoke/cases/bintools.py`, matrix 830/831). PATH is `/bin:/sbin:/system:/opt/dev:/opt/bin`.

- `cc a.c b.c -o prog`, `c++ a.cpp -o prog`: compile and link; `-O1` by default, `-O0/-O2/-O3/-Os` by flag.
  C++ defaults: C++20, `-fexceptions -frtti`, our libc++ headers, `libfeatheros_eh.a`.
- `swiftc a.swift b.swift -o prog [-O] [-embedded] [-c] [-I dir] [-Xcc flag] [-v]`: full Swift by
  default; `swift-frontend -c` then `ld.lld`. The module cache is `/opt/work/.swift-module-cache`
  (`/tmp` is 4 MiB). Not tested end to end: no `swift-frontend` binary was available to the lane.
- A user program that dies on a CPU fault makes the kernel print `KERN/USERFAULT pc ... image <base>`; the
  program is position-independent and loaded at a random base, so `symbolizer -e <program> <pc minus image>`
  (or `addr2line -f -e ...`) names the function and `file:line` when the program was built with `-g`.
- Work in `/opt/work` (world-writable, on the tools disk).

## Mechanism

- `/bin/toolrun` (in the base image) is a multicall launcher. `/opt/dev/<name>` are symlinks to it;
  `/opt/dev/toolrun.conf` (`name pages program`, written by `tools/create_toolchain_disk.py --dev-ux`)
  gives the real program and its page limit. It spawns it with `posix_spawnattr_setpagelimit_np`
  and forwards the exit status. `toolrun -l` prints the table. Limits: clang 65536, ld.lld and
  swift-frontend 131072, llvm-ar/llvm-mc/ninja 65536.
- Chosen over a kernel facility (ELF note or metadata honoured by posix_spawn): no syscall-ABI
  change and the limits are a text file on the disk.
- clang with several jobs (compile + link) runs each job in a child with the default 16384 pages,
  which cannot hold clang. The launcher therefore splits a compile-and-link command into one
  `clang -c` per source and one link (`src/user/compile_split.cpp`); objects are `.<stem>.<n>.o`
  in the current directory, removed afterwards.
- `clang.cfg` / `clang++.cfg` beside the binary (written for both names) hold target, sysroot
  includes, `-nostdlib`, crt0 and the libraries as linker inputs, and the lld flags. The link job
  is the driver's "gcc" job; `-ccc-gcc-name ldshim` makes it `/bin/ldshim`, which turns the
  gcc-style arguments into `ld.lld` arguments (`src/user/link_shim.cpp`) and runs it at 131072
  pages. No change to `llvm.patch` or to the clang binary.

## Mounting

Unchanged and already automatic: `later mount -s -w 600 -t ext4 LABEL=FEATHERTOOLS /opt` in
`initramfs/init.conf` (a second virtio disk, or the USB stick's tools partition). It is silent when
no such disk exists; the tools then say `toolrun: /opt/dev/toolrun.conf: cannot open`.

## Shipping options (not changed; owner decides)

Sizes (x86-64): clang 93 MB, ld.lld 56 MB, llvm-ar 12 MB, llvm-mc 14 MB, ninja ~3 MB, libs 5 MB,
SDK headers 2.4 MB (+ swift-frontend 144 MB, Swift SDK 23 + 75 MB). The default ISO is 126 MiB.

- Separate disk or partition (today): base image stays small, tools are optional; one extra
  disk or `TOOLS_MIB` partition (2048 for the full set) to create and attach; building it takes minutes.
- In the default image: about +200 MB (C/C++ only) to +450 MB (with Swift); every ISO, boot and
  stick write grows accordingly, but there is nothing to attach. The initramfs must not carry it:
  it would go on the root volume, which has to grow.

## Limits

See `docs/limits.md`: one link job at most 131072 pages; `/tmp` 4 MiB; the console shell has no
job control, so a build blocks the prompt.
