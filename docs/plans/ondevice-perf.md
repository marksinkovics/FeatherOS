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

## USB stick (perf lane 2)

Owner report: on the dev stick (laptop, 16 GiB) a hello-cpp compile took 1-3 minutes with the Task Manager's disk busy and memory idle. Reproduced in QEMU with the tools disk on `usb-storage` behind `qemu-xhci` (`PERF_USB=1`, cases 900/901 by interrupts, 902 with `usb=poll`), reading `/proc/perf` `disk_read` (reads, ticks, sectors) between the marks of the 790 session. Guest time on a loaded host: the counts are exact, the milliseconds are rough.

Diagnosis: the page cache is not the problem (a quarter of the free frames, 16-page read runs, the second compile reads 100-180 times against 600-780 for the first). Two things cost the time:

1. A polled xHCI controller (no MSI/MSI-X/INTx worked, `KERN/I: USB: xHCI ..., polling` in `dmesg`) saw a finished transfer only at the next timer tick (100 Hz in QEMU's PIT fallback: 10 ms). A SCSI command is three transfers (command, data, status), so each device read took 27 ms. 2139 link reads alone cost 60 s.
2. Misses of single pages after a cached page (ld.lld, stdio, ext4 metadata scans) each cost a device read of 4 KiB: 2139 reads of 7.7 KB average in the link phase.

| Phase (x86-64, tools disk on USB) | reads before | reads after | ms per read before | after |
| --- | --- | --- | --- | --- |
| `clang++ --version`, cold | 575 | 484 | 27 (polled) | 0.8 |
| first compile | 774 | 614 | 27 | 2.3 |
| second compile | 158 | 179 | 27 | 7.9 |
| link | 2139 | 535 | 28 | 7.3 |
| disk time, whole session | 102 s polled, 12.3 s MSI-X | 7.1 s polled, 1.9 s MSI-X | | |

Changes: `PageCache::SetReadAhead` (the kernel sets 16): a single-page miss whose previous page is cached reads the following uncached pages in one device read; the event task of a polled controller yields instead of sleeping for 20 ms after each finished transfer. Cases 900/901/902 bound the second compile (at most 300 reads and half the first's), the link (900 reads) and the average read time (15 ms).

Not changed, proposed: xHCI interrupt moderation is 1 ms (`InterruptModeration = 4000`, one wait per transfer); 64 KiB SCSI commands (a bigger `MaxTransferBytes` needs more TRBs per transfer); the first compile still reads 31 MB. Not verified on hardware: whether the owner's controller polls (`dmesg | grep xHCI`), and the CPU share of the compile on the laptop.
