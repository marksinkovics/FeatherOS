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

## Write path (perf lane 3)

Owner report: the `hello-ui-swift` build takes 300+ s from a USB 3 stick, C++ 34 s. Throttled QEMU (35 MB/s read and write, `PERF_STICK_WBPS` sets the write rate) showed few, small reads but tens of thousands of device writes. Case 903 prints the size histogram of both directions (`readsize`/`writesize` in `/proc/perf`).

Diagnosis (hello-swift `make`, x86-64): 39,294 device writes, all 4 KiB (161 MB, 27.7 s in disk) for only 283 `write` calls. Cause: the `Read`/`Write` syscalls moved file data through a 512-byte kernel buffer, one filesystem call per chunk, so every 512 bytes of a file was a read-modify-write of a 4 KiB block and one device command; the ext4 extent path's own coalescing never saw more than 512 bytes. The journal was not the cost: metadata is already batched in memory and committed every few seconds (`CommitDue`), and file data goes down per `write` call.

Fix (`src/kernel/process.cpp`, `BulkBuffer`): a regular file's `read`/`write` uses a heap staging buffer of up to 64 KiB (the 512-byte stack buffer remains for other kinds, small calls and a failed allocation). Same step after: 410 writes, 20.4 MB (typically 64 KiB), 0.4 s in disk, whole case 151 s -> 62 s. Case 903 now fails when a step writes over 4 MB at an average under 8 KiB per command.

Not done: a write-back page cache (dirty pages flushed by a background task). With 64 KiB commands the write cost on the throttled stick is 0.4 s of 62, so the data-safety trade-off (a pulled stick losing the dirty window) is not worth taking; `write` still reaches the device before it returns.

Whole scenario after the fix (throttled 35 MB/s both ways, 8 GiB): `ui-swift` first build 3333 writes, 52.2 MB, 1.0 s in disk (reads 4101, 253 MB, 3.5 s); second build 474 writes, 0.2 s; hello-swift 408 writes, 0.1 s; hello-cpp 64 writes. Before, hello-swift alone was 39,294 writes and 27.7 s. What is left in `ui-swift`: 2676 single-block (4 KiB) writes. They are not the journal: batching the journal log and checkpoint blocks into runs (branch `feat/ext-journal-batch`, not merged) left case 903 at 3341 -> 3408 writes and 2685 -> 2738 single-block ones. The source is unidentified; file data written 4 KiB per `write` call is a guess. Next step if a real stick shows write time: tag each device write by caller and count. The rest of the 300 s is CPU.

### As built: write attribution (2026-12-28)

`/proc/perf` now has `wsrc <process> <syscall> <write length bucket> <device writes> <sectors>` (the process and syscall running when the device write was issued; `(kernel)` with syscall 0 is a background task) and `wcall <process> <length bucket> <calls>` (`write` calls by process and length). Case 903 prints them as `DEVPERF-SRC`/`DEVPERF-CALL` (`DEVPERF_STEPS=0` runs only the first `ui-swift` build). Code: `Perf::BeginSyscall`/`CountDiskWrite` (`src/kernel/perf.h`), `TaskLocal` fields in `scheduler.h`.

First `ui-swift` build on the dev stick (x86-64, 35 MB/s throttle): 3471 device writes, 52.9 MB, 1.1 s in disk.

| Source | writes | bytes |
| --- | --- | --- |
| `ld.lld` `write` of 16-32 MiB (one call) | 356 | 23.2 MB |
| `swift-frontend` `write` calls of at most 512 B (2076 calls) | 2076 | 8.5 MB |
| `swift-frontend` `write` of 128 KiB-8 MiB (about 880 calls) | ~870 | ~19.6 MB |
| `swift-frontend` other sizes | ~35 | ~0.3 MB |
| `(kernel)` background (journal commit, flush) | 87 | 0.36 MB |
| `ninja`, other | 4 | 0.02 MB |

The single 4 KiB writes (2811) are the 2076 tiny `write` calls of `swift-frontend` (each a read-modify-write of one block that reaches the device before `write` returns, the same block up to 8 times) plus about 735 from metadata of large writes and the journal. The journal and checkpoint are not the source (87 background writes).

Cost model, harsh stick (150 IOPS, 1.5 MB/s writes): all writes about 3471 / 150 = 23 s plus 52.9 MB / 1.5 = 35 s, so about 58 s; reads about 4128 / 150 = 28 s plus 7 s; CPU and the rest of the 300 s is more than two thirds. The 2076 tiny writes are 14 s (commands) plus 6 s (8.5 MB), about 20 s or 6 % of the build; the bandwidth floor is the 23 MB `ld.lld` output and 19 MB of `swift-frontend` output, which no merging removes.

Not done: a per-open-file write-back window (merge appends into 64 KiB, flush on close, `fsync`, exit, and before any `read`/`stat`/`rename`/`unlink`/mmap of the file by any process). A window must stay coherent with every other path to the same file, a change across `files.cpp`, the VFS and process exit for at most 6 % of the build, so it is not shipped; the trade-off (a pulled stick loses the open files' last chunk) stays the owner's to accept. The cheaper route is the writer: find which output `swift-frontend` writes in 512-byte calls (about 1 MB in total) and give it a larger buffer in the swift patch.


### As built: st_blksize (2026-12-28)

`raw_fd_ostream::preferred_buffer_size()` (LLVM, used by `swift-frontend`) returns `st_blksize`, and `stat` reported 512 for every file; it now reports 64 KiB for regular files and block devices and 4096 for the rest (`LibC::PreferredBlockSize`),. `st_blocks` is unchanged.

First `ui-swift` build on the dev stick (x86-64, 35 MB/s throttle), before then after: `swift-frontend` `write` calls of at most 512 B 2076 then 20; device writes 3477 then 793 (single-block 2818 then 119), 52.9 then 44.2 MB, 1.0 s then 0.3 s in disk; case 903 (`DEVPERF_STEPS=0`) 334 s then 314 s.

`BUFSIZ` stays 512: 4096 added 16 pages of static `FILE` buffers to every program image and failed the shell page-limit check (16297 pages of 16300). Gap: stdio output still uses 512-byte buffers (`setvbuf` ignores the size).
