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

## swift-frontend profile

Measured 2026-12-30 with `SWIFT_PROFILE_TEST=ON ./build.sh --arch x86_64 test` (QEMU TCG, 4 CPUs, `tools/smoke/cases/swiftprofile.py`): `hello-ui-swift`-style window program, cold module cache, then warm with `fprof record --stacks`. QEMU numbers rank costs; they are not laptop times (QEMU warm 17 s against 92 s on the owner's laptop; cold 168 s against 194 s). The laptop gap is therefore not CPU or allocator work that QEMU also does; run `fprof` and `/proc/perf` there next.

### What the samples mean

The sampler records only interrupts that land in user mode (timer ticks). A tick that fires while the process is inside a system call is delivered on the return to user mode, so its RIP is the syscall stub: the `Syscall` leaf is a proxy for time in the kernel, and the caller frame says which call. Kernel-mode time itself is not sampled. The first run of this session also counted `int $0x80` entries as samples (they hit the same `vector >= 32` path); that is fixed (`exceptions.cpp`, vector 0x80 is skipped), which also changes the always-on `/proc/perf` sample bins: they no longer count system calls.

### Results (warm run, 965 samples, 0 dropped)

Leaf (self) share: syscall stub 30.2%; memcpy family 12.8% (`CopyBytes` 5.2%, `CopyWords` 2.7%, `memcpy` 2.3%, `strlen` 1.9%); heap allocator leaf 3.9% (`TailFreeBlock` 2.7%); everything else is under 1% per function (swift/clang/LLVM spread over thousands of functions, no hot spot). Leaf by subsystem: other (libc, stubs, unnamed) 61.5%, Swift Sema/SIL/IRGen 16.0%, clang Sema/AST 5.9%, LLVM 5.7%, memcpy family 4.7% by name, malloc/free 3.3%, clang Serialization/PCM 1.8%.

Syscall stub samples by caller (share of all samples): `stat` 20.1% (194), `ExtendHeap` 3.8%, `open` 2.8%, `realpath` 1.5%, `read` 0.9%, directory reads 0.8%. Inclusive: `stat` from `llvm::sys::fs::status` / `clang::FileManager::getStatValue` 20%; `ASTContext::canImportModuleImpl` (module probing) 13%; `ClangImporter::loadModuleClang` 10.8%; `CompilerInstance::setup` 20.7%.

`/proc/perf` over the warm run (1 s = 1.0013e9 ticks): 7476 system calls; `stat` 587 calls, 1973 ms (3.4 ms per call); `page_fault` 1113 faults, 3242 ms, all of it `lazy_fill` (1080 fills, 3231 ms, 3.0 ms per fill) which is 19% of the 17 s run; `heap_grow` 618 calls, 860 ms; `program_load` 572 ms (spawn); `disk_read` 478 reads, 250 ms. `ReadClock` 1216 calls, 1 ms in total. Cold run: 1490 faults 1916 ms, 1924 disk reads 989 ms, 423 disk writes 177 ms; the cold-warm gap (168 s against 17 s) is clang building the PCMs in process (CPU), after which the cache holds one hash directory and `modules.timestamp`.

### Hypotheses

- (a) Allocator: mostly dead. Heap leaf 3.9%, malloc/free anywhere in the stack 8.1% (inclusive, mostly the `ExtendHeap` syscalls underneath). Libc `memcpy`/`CopyBytes` at 12.8% self is larger and is built -O0 (stack spills in the disassembly), so it is the cheaper win.
- (b) Stat walk: confirmed as the largest named cost. 587 `stat` calls in the warm run at 3.4 ms each; `canImportModule` probes module paths. Not yet a laptop-USB number.
- (c) Page faults: confirmed, second largest: 19% of wall time in `lazy_fill` at 3 ms per fault (no fault-around, one 4 KiB page per fault, `program_read` 236 reads of the binary). The binary is 144 MB.
- (d) Clock syscalls: killed. 1216 `ReadClock` calls cost 1 ms in total (the tick samples that sit under `clock_gettime` in the first run were the `int $0x80` artefact above).
- (e) Module cache miss: killed for the warm run; the second compile adds only `modules.timestamp` and no new hash directory. A `.pcm` count was not taken.

### Ranked fixes (gain, effort)

1. Fault-around / bulk fill for file-backed program pages in the lazy fill path: 3 ms per fault, 19% of wall; medium effort in the kernel, measurable with `event lazy_fill`.
2. Cheaper `stat` (directory-entry or negative-lookup cache in the VFS for repeated probes of missing paths): 12-20%; medium effort. Check on the laptop first, where each stat may touch USB.
3. Build libc `memcpy`, `memset`, `strlen`, `memcmp` and the allocator at -O2 regardless of `BUILD_TYPE` for programs shipped in the toolchain disk: about 10%; small effort (compile options on `src/libc/`).
4. `ExtendHeap` in larger steps (618 calls, 860 ms, 5%): small effort.
5. Run `fprof record` and the `/proc/perf` dumps on the T480 or the laptop to find out why that machine is 5 times slower than QEMU: likely disk (`disk_read` ticks) or page-fault cost on real hardware.

### Profile on the laptop

On the dev stick: `sudo /opt/work/profile [project dir] [pages]` (`tools/usb_projects/profile`; default `/opt/work/hello-ui-swift`, 98304 pages). It empties the module cache, then runs `fprof record --stacks swift-frontend @compile.rsp` twice (cold, warm), writes `profile-report-N.txt` (`/proc/perf`, `/proc/stat`, `/proc/diskstats`, `/proc/battery` before and after, wall time, top lists), `profile-N.raw` and `profile-stacks-N.txt` to `/opt/work` and copies them to `logs/` on the FEATHERLOG partition. fprof profiles the spawned process only, so the compile is run directly (what ninja's `compile` rule runs), not through ninja. Host symbolization: `tools/profile_symbolize.py profile-stacks-1.txt build/x86_64/swift-frontend.unstripped`. The profile runs as root, so it removes the module cache and `build/hello*` when it ends: root-owned copies (cache directory mode 0750, `build/hello.o`) could not be read or removed by the desktop user's build, so a later build and Clean Build Folder failed (found on the laptop 2027-01-02; reproduced in QEMU as `rm: build/hello.o: cannot remove` and a root-only cache; the next build is cold). `/opt/work/cachecheck` asserts this after the profile. QEMU check: `USB_STICK_TEST=ON USB_STICK_PART=profile X86_UEFI=ON PERF_STICK_IMAGE=<dev stick> ./build.sh --arch x86_64 test`.

### The profiler as a permanent tool

Kernel side: `Process::SampleUser` (called from the user-mode interrupt path) writes a `ProfileRecord` (`src/user/profile_abi.h`: sequence, ticks, process, thread, depth, up to 24 frame-pointer frames, 224 bytes) into a 4096-entry seqlock ring for one target process. It reads user stack words with `TryLock` on the process memory lock and no page faults; if the lock is busy only the PC is recorded. Cost when off: one atomic load per tick. Trace requests 12-14 (`ProfileStart` returns the image load bias, `ProfileStop`, `ProfileRead` from a sequence number) are gated by the existing `MayTrace` right (a new right bit was not added), and a single owner at a time. A sample taken on a function's first instruction misses its caller (frame pointer not pushed yet).

File format: 64-byte `ProfileFileHeader` (magic `FPROF001`, image base, ticks per second, record count, dropped) followed by the records. `src/user/profile_report.{h,cpp}` (unit tests `[profile]`) serializes, parses, aggregates (self, inclusive once per sample) and prints top and tree text.

CLI: `fprof record [-o file] [-p pages] [-s elf] [-n top] [--stacks] <prog> args` and `fprof report [-s elf] [-n top] [-t percent] [--stacks] <file>`. On-device symbolization reads the ELF `.symtab` only (`Debug::SymbolTable`, capped at 100000 symbols, so it cannot cover the 411k-symbol swift-frontend; no DWARF lookup yet). For large binaries use `--stacks` and the host script: `tools/profile_symbolize.py session.txt build/x86_64/swift-frontend.unstripped` (needs `llvm-nm`, `llvm-cxxfilt`).
