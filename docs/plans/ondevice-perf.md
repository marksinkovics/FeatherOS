# On-device compile speed (perf lane)

Goal: find what makes `clang`/`clang++` slow inside FeatherOS and fix the cheap parts. Measured in the guest with `/proc/perf` (`PERF_TEST=ON`, case 790/791, `tools/smoke/cases/perf.py`). Guest time is TCG time on a loaded host, so each number is a rough order, not hardware time; ratios between runs are what count.

## Instrument

`/proc/perf` (`src/kernel/perf.h`, `perf.cpp`): `freq`, `now` (fine counter), `syscall <n> <calls> <ticks>` per syscall number, `event <name> <calls> <ticks> <units>` for page faults, program file reads (units = bytes), segment copies, segment maps (units = pages), whole program loads, heap growth (units = pages) and disk reads/writes (units = sectors), and `sample <tag> <offset> <count>` bins of a timer-tick PC sampler (user PCs in an image are tagged with the image's page count; kernel PCs with 0xFFFF). Cost: a few relaxed atomic adds per syscall, event or tick; no allocation.

## Profile (x86-64, Debug, `clang++` on the 40-line `<vector>`/`<string>` file)

| Step | Guest time | Finding |
| --- | --- | --- |
| `clang++ --version`, cold | 13-20 s | loader reads 97.8 MB: 1531 file reads, 22,653 disk requests of 4 KiB (13-15 s of the load) |
| ... warm | 4-6 s | `program_read` (copy from the cache) 1-5 s, zeroing 23,050 pages 0.3-0.9 s, 173,720 relocation copies 0.2-0.5 s |
| compile (driver + cc1 = two loads) | 18-30 s | two loads are 8-11 s of it; the rest is clang in user mode |

Top costs: (1) cold block reads in 4 KiB requests, (2) the eager loader repeated at each exec (two per compile, plus `withpages`), (3) user-space libc built at -O0: sampled user PCs are mostly the allocator (`TailFreeBlock`, `Insert`, `TakeFreeBlock`), `CopyBytes` and `Contains`; the byte loops of `memset`/`memmove`/`memcmp` cost about ten times a word loop.

Syscalls are not a cost: `Open` 1.8-1.9 ms each (about 1,500 calls), `Read` 0.2-0.3 ms; `Sleep`/`Wait`/`Poll` time is blocking, not work.

## Fixes

1. Page cache run reads (`src/fs/core/common/page_cache.cpp`, `ReadRun`): a read that covers whole uncached pages fetches up to 16 consecutive pages in one device read straight into the caller's buffer, then copies each page into a cache frame (same epoch and generation checks as `ReadPage`; a cached page ends the run). Before/after, x86-64, cold `clang++ --version`: disk requests 22,653 to 1,477, disk time 15.6 s to 2.4 s, `withpages` 15.2 s to 6.2 s; first compile `withpages` 41.9 s to 19.8 s. Unit test `[readahead]`.
2. libc `memset` (aligned 8-byte stores), `memcmp` (aligned 8-byte equality skip) and `memmove` (word `CopyBytes` for a forward copy or a non-overlapping range): about ten times faster at -O0. Not measured inside clang: that needs clang relinked with the new `libfeatheros_c.a`.

## Remains

- The loader still reads and copies the whole image at each exec; file-backed `mmap` is not available (R2). A warm load costs 4-6 s (copy plus zero plus relocations); a lazy loader would need demand paging of image pages.
- The allocator (one lock, byte-granular lists) dominates user samples; a size-class free list is the next step.
- aarch64 numbers: see `docs/limits.md`.
