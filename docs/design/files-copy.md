# U3: the copy engine of Files (design)

Written 2026-12-11 for `docs/plans/viewer-usb.md`, Lane U, task U3; revised the same day to the owner's decisions at the end. Nothing is built. The UI (U4) is not designed here; only what U4 calls, the question it shows and the clipboard type it needs.

## Scope

`Operations::Copy(items, destination_folder)`: copies files, folders and links into a folder, in small steps the window runs one per frame, with Cancel between steps, progress numbers, a Continue or Stop question for an unreadable source item, and a result per item. Pure over `OperationFiles` and `DirectorySource` (M44 1.5), host-tested over a fake with fault injection and over a real temporary folder. It writes to real drives, so it is a risky task: invariants, tests and mutations below.

Not here: move (M45 1.4's `rename` and copy-then-remove), Replace and Skip questions for a name clash, drag and drop (M45 1.3), the progress row, the question's window and the clipboard wire (U4).

## What exists, and what it lacks

- `OperationFiles` (`src/user/apps/files/file_info.h`) is the trash library's `Files` plus `Lstat` and `Resolve`. Its file calls are whole-file (`CreateFile`, `ReadFile` with a limit): nothing reads or writes in chunks, reads a link, makes a link, sets a mode or asks for free space. `DirectorySource` (same header) lists a folder in parts (`Open`, `ReadNames`, `Close`); `HostFiles` and the tests' `FakeFiles` implement both.
- `Trash::Error` (`src/user/desktop/trash/trash.h`) has no disk full, read-only or I/O error: `FromErrno` in `system_files.cpp` maps `ENOSPC`, `EROFS`, `EIO` to `Other`, and `host_files.cpp` maps everything but `ENOENT`, `ENOTDIR` and `EACCES` to `Other`.
- The trash does not move across volumes: `rename` gives `EXDEV`, the library's `CrossDevice`, and Files says "This file cannot be moved to the Trash from here". No code in the tree copies a file between volumes.
- M45 1.2, 1.4, D12, D14, I5 to I7 designed a transfer engine and a Files kind for the clipboard. They are M45b: designed, not built. This document follows them except where listed under "Departures from M45".
- libc has `open` with `O_EXCL`, `O_NOFOLLOW`, `O_NONBLOCK`; `O_CREAT | O_EXCL` gives `EEXIST` for any existing name, a dangling link too, decided by the kernel under the volume's lock (`docs/posix.md`). Also `readlink`, `symlink` and `mkdir` (both `EEXIST` on a taken name), `chmod` (follows links), `statvfs` (from `/proc/fsstat`; `ST_RDONLY` only; `fstatvfs` missing), `sync`. Missing: `fchmod`, `futimens`, `utimensat`, `fsync`.
- FAT16 (`docs/posix.md`, `docs/limits.md`): names of at most 63 ASCII characters, matched without case; no links of either kind (`EPERM`); `chmod` gives `EPERM`; modes reported as `0644`/`0755`; times reported as 0; writes go through at once. ext2 is synced every 5 s.

## Decisions

- **C1. One engine object per copy: `CopyJob`.** `Operations::Copy` checks the request and fills a job; the view calls `Step()` once a frame until it returns false. The job holds references to the `OperationFiles` and the `DirectorySource`, so it lives in the view while the view lives. One job per window at a time (U4 refuses a second Paste while one runs).
- **C2. Plan first, then copy.** The plan walks the sources without following links and records every entry (relative path and the `FileInfo` of its `lstat`), counts, bytes and the problems it can already see. Nothing is written until the plan is whole and passes. The copy then works through the recorded list, so it copies what the plan saw (M45 D12): an entry made later is not copied, an entry changed since is reported. Because the plan is whole before the first write, nothing the job makes is ever in it.
- **C3. Every node is made under its final name, exclusively (O1).** A file by `CreateExclusive` (`O_CREAT | O_EXCL | O_NOFOLLOW`), a folder by `MakeDirectory` (`mkdir`), a link by `MakeLink` (`symlink`). Each refuses a taken name with `Exists`, decided by the kernel in the call itself, so there is no check-then-create gap and no rename. No temporary names. A folder's entries are made inside it as soon as it exists, so a folder in progress is visible with the part already copied.
- **C4. A name that exists gives a new name; nothing is replaced.** Keep Both only, Finder style: `report.txt` gives `report copy.txt`, then `report copy 2.txt` to `report copy 999.txt`, then `TooMany` for that item (skipped and reported). The suffix goes before the last dot of a file's name when that dot is not the first character; folders, links and names like `.bashrc` or `Makefile` get it at the end. A name made too long for the destination by the suffix loses characters from the end of its stem, on a UTF-8 boundary. The rule runs on `Exists` from the create: the job tries the name, and on `Exists` the next candidate; it never `lstat`s a candidate first. FAT16's create ignores case, so `A.TXT` blocks `a.txt`.
- **C5. Cancel and a failed file remove only the file in progress (O2).** The file in progress is the one file the job has created and not yet finished (closed, size checked, mode set). Its volume, node and kind come from its own create (`fstat` of the new handle). On `Cancel`, on a stopping failure, or when that file itself fails (a source read error, `Changed`), the job closes it and removes it by `Unlink` only if `lstat` of its path gives exactly that volume, node and kind. A mismatch or a failed `Unlink` leaves it; the result names it. Finished files, folders and links the job made stay, also inside a folder that is not finished.
- **C6. Links are copied as links.** `ReadLink` gives the target text; `MakeLink` stores it unchanged. Never followed, never rewritten, a dangling one too. Onto a volume that cannot hold links (`VolumeKind::Fat16` in the plan, or `NotSupported` from `MakeLink`) each link is skipped and reported, `NoLinksHere` (O6).
- **C7. Only regular files, folders and links.** Devices, FIFOs and sockets (`NodeKind::Other`; ext2 nodes without type bits fall here too) are skipped and reported, never opened.
- **C8. Identity everywhere (M44 D18, M45 D12).** Each top-level item is a `Subject`; the engine checks its `lstat` node, volume and kind. A source file is opened with `O_RDONLY | O_NOFOLLOW | O_NONBLOCK` and its `fstat` must give the node, volume and kind the plan recorded, or the entry is `Changed`. That closes the gap between the check and the open: a file swapped for a link or a FIFO is never read.
- **C9. A folder is never copied into itself.** For every folder among the items: the destination's real path (`Resolve`) is not the item's real path or below it, and no folder on the destination's path, from the destination up to `/`, has the item's volume and node (`lstat` of each prefix). The text check catches the common case; the identity walk catches FAT16's case-blind names and a path that reaches the same folder another way. During the plan's walk, a folder whose identity is the destination's is not entered (`IntoItself`).
- **C10. Refusals before anything is written.** The destination: not a folder (`lstat` after `Resolve`), a protected place (`Trash::CheckPlace` of each item's path in the destination with `with_mounts` false: the trash, `/system`, `/proc`, `/dev`), read-only (`ST_RDONLY`), not enough room. The sources: under `/proc` or `/dev` (generated or device files; `/system` may be copied from), changed since the listing, more than the limits.
- **C11. Room: checked before and during.** Before: the sum over the plan of each file's size rounded up to the volume's block size, plus one block for each folder and link, must not pass the free bytes of `statvfs`. During: free bytes are read again at each top-level item and after each 4 MiB written; less than the plan still needs stops the job with `NoSpace` before more is written. A write that gives `ENOSPC` stops it too. FAT16 also refuses a file of 4 GiB or more (`TooLarge`, per entry, in the plan).
- **C12. Four kinds of problem (O7).**
  - *Refused:* the plan's refusals (C9, C10, C16) refuse the whole job; nothing is written.
  - *Asked:* an unreadable source entry: `Denied` from `OpenRead`, a listing or `ReadLink`, and `Io` from a call on a source volume. A file in progress that this hits is removed first (C5). Then the job asks Continue or Stop (C13). Continue skips that entry only (a folder that cannot be listed is not made) and the next unreadable entry asks again; Stop ends the job as a stopping failure.
  - *Skipped and reported, no question:* `Special` (C7), `NoLinksHere` (C6), `NameNotAllowed`, `TooLarge`, `Changed` (C8; its copy removed by C5), `TooMany` names (C4), and a mount point inside a folder (C17, noted as `OtherDisk`).
  - *Stopping:* a problem of the destination: `NoSpace`, `ReadOnly`, `Denied` on a create, `Io` on the destination volume, the destination gone. The file in progress is removed (C5), finished nodes stay, the rest are reported as not copied.
  A folder with skipped entries is still made and its result counts them.
- **C13. The question is a callback of the engine.** When C12 asks, `Step` calls the job's `CopyAsk` with a `CopyQuestion` (item, relative path, failure). The callback answers `Continue`, `Stop` or `Later`. `Later` puts the job in `Asking`: `Step` then does nothing and returns true until the view calls `Answer(Continue)` or `Answer(Stop)`; `Cancel` while asking ends the job as `Cancelled`. Nothing is open while the job asks (C5 closed it). U4 answers `Later`, shows the question in the progress window, and calls `Answer`. Without a callback (headless use, tests that set none) the answer is `Stop`.
- **C14. Mode yes, times no, owner the person (O5).** Files are created `0600`, folders `0700`, so a copy in progress is private. A file gets its mode when it is whole (closed, size checked); a folder when all of its entries are done, so deepest first (a `0555` folder would refuse its own contents otherwise). The mode is the source's `& 0777` (set-ID and sticky bits never copied, M45 I5 and security I5), set by `SetMode` after an identity check, because `chmod` follows links. `NotSupported` (FAT16, tmpfs) is ignored. On `Cancel` or a stopping failure, each folder the job made gets its source's mode in the same way, deepest first (open question Q1). Times are not kept: libc has no `utimensat` or `futimens`, and FAT16 reports times of 0 anyway. The owner is the person running Files.
- **C15. A step is small.** Plan: at most 64 `lstat` calls and 256 names read a step (M44 I15). Copy: at most 64 KiB of data or 8 name operations a step (create, close, make a folder, make a link, set a mode, `lstat` for identity, remove), whichever comes first; a 64 KiB read and its write count as one data unit. Ending (C5, C14): 8 name operations a step. A step that calls `CopyAsk` makes no other call after it.
- **C16. Limits (O10).** At most 10 000 entries in one job (Files lists 10 000 names of a folder), 64 levels (`Trash::MaxDepth`), 64 items, 4096 names in one source folder (`Trash::MaxListedNames`), paths of 1023 bytes. Past any of them the plan refuses the whole job (`TooMany`, `TooDeep`, `NameTooLong`), nothing written.
- **C17. No crossing into another volume, `/proc` or `/dev` (O12)** (`cp -x`, as Finder): inside a walk, a folder whose volume differs from its parent's is a mount point; it is left out (not made on the destination) and noted as `OtherDisk`. `/proc` and `/dev` are such mounts, so a copy of `/` leaves them out. A top-level item may itself be a mount point (copying a whole stick from `/media`).
- **C18. Hard links in a source become separate files.** Copying them as links would need a table of nodes and a destination that holds hard links.
- **C19. `Sync()` once at the end (O11)** of a job that made anything (libc `sync`), also after `Cancel` or a stop: ext2 writes back only every 5 s, and a stick is pulled soon after a copy. Not per file: `sync` flushes every volume.

## The interface

### Additions to `OperationFiles` (`src/user/apps/files/file_info.h`)

```cpp
enum class VolumeKind : uint8_t { Ext, Fat16, Temporary, Other };

struct VolumeInfo
{
    uint64_t free_bytes = 0;
    uint32_t block_bytes = 4096;
    bool read_only = false;
    VolumeKind kind = VolumeKind::Other;
};

// Every handle is the implementation's; 0 is never a handle.
virtual Error OpenRead(const std::string& path, int64_t* handle, FileInfo* opened) = 0;
// Exists for any name taken, a dangling link too; never opens what is there.
virtual Error CreateExclusive(const std::string& path, uint32_t mode, int64_t* handle,
                              FileInfo* created) = 0;
// *got 0 is the end.
virtual Error ReadChunk(int64_t handle, char* buffer, size_t capacity, size_t* got) = 0;
// All of size or an error.
virtual Error WriteChunk(int64_t handle, const char* data, size_t size) = 0;
// The close's own error counts: a failed close is a failed write.
virtual Error CloseFile(int64_t handle) = 0;
virtual Error ReadLink(const std::string& path, std::string* target) = 0;
// Exists for a name taken.
virtual Error MakeLink(const std::string& target, const std::string& path) = 0;
virtual Error SetMode(const std::string& path, uint32_t mode) = 0;
virtual Error Volume(const std::string& path, VolumeInfo* info) = 0;
virtual void Sync() = 0;
```

Folders are listed through `DirectorySource` (`Open`, `ReadNames`, `Close`), which `HostFiles` and `FakeFiles` already implement; no list calls are added. `opendir` follows a link, so a folder is listed only after `lstat` says it is a folder with the planned identity, and its identity is checked again after the listing.

`HostFiles` implements the additions over libc: `OpenRead` is `open(O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC)` and `fstat`; `CreateExclusive` is `open(O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, mode)` and `fstat`; `MakeLink` is `symlink`; `SetMode` is `chmod`; `Volume` is `statvfs` (`f_bavail * f_frsize`, `ST_RDONLY`) and the type of the longest `/proc/mounts` point that prefixes the resolved path; `Sync` is `sync`.

`Trash::Error` gains `NoSpace` (`ENOSPC`), `ReadOnly` (`EROFS`), `Io` (`EIO`, `ENXIO`, `ENODEV`), `NameRefused` (`ENAMETOOLONG`, `EILSEQ`, `EINVAL` from a create) and `TooBig` takes `EFBIG`. `ELOOP` from `O_NOFOLLOW` maps to `NotFound`, which Files reports as `Changed`. Both mappings take them: `FromErrno` in `system_files.cpp` and the one in `host_files.cpp`. Every switch over `Trash::Error` (`trash.cpp`, `operations.cpp`, `view.cpp`) must keep treating the new values as `Other` did; the implementer checks each.

### The job (`src/user/apps/files/copy.{h,cpp}`, new)

```cpp
enum class CopyState : uint8_t { Planning, Copying, Asking, Ending, Done, Stopped, Cancelled };

struct CopyProgress
{
    CopyState state = CopyState::Planning;
    uint64_t bytes_done = 0;
    uint64_t bytes_total = 0;     // known once the plan is whole
    uint32_t entries_done = 0;
    uint32_t entries_total = 0;
    uint32_t item = 0;            // index of the top-level item in work
};

struct CopyQuestion
{
    uint32_t item = 0;
    std::string relative;         // below the item, empty for the item itself
    Failure failure = Failure::None;  // Denied or DriveGone
};

enum class CopyAnswer : uint8_t { Later, Continue, Stop };

// Called from Step for an unreadable source entry (C12, C13).
using CopyAsk = std::function<CopyAnswer(const CopyQuestion&)>;

struct EntryProblem
{
    std::string relative;         // below the item, as a Foreign for the view
    Failure failure;
};

struct ItemResult
{
    std::string name;             // the source's name
    std::string made;             // the top-level name made; empty when nothing was made
    bool whole = false;           // made, nothing skipped, not stopped
    std::string left;             // a file in progress that could not be removed
    Failure failure = Failure::None;
    uint32_t skipped = 0;         // entries left out of a made folder
};

class CopyJob
{
public:
    bool Step();                  // false once Done, Stopped or Cancelled
    void Cancel();                // takes effect at the next Step, between chunks
    void Answer(CopyAnswer answer);  // Continue or Stop; only while Asking
    const CopyQuestion* Question() const;  // non-null only while Asking
    CopyProgress Progress() const;
    Failure Stop() const;         // why the job stopped, None otherwise
    const std::vector<ItemResult>& Results() const;
    const std::vector<EntryProblem>& Problems() const;  // at most 64 kept, the rest counted
};

// Checks the destination and the subjects; the plan runs in the job's first steps.
Failure Operations::Copy(const std::vector<Subject>& items, const std::string& destination,
                         DirectorySource& lists, CopyAsk ask, CopyJob* job);
```

`Failure` (`operations.h`) gains `NoSpace`, `ReadOnly`, `DriveGone` (an `Io` error), `Denied`, `IntoItself`, `TooDeep`, `TooLarge`, `NameNotAllowed`, `NoLinksHere`, `Special`, `OtherDisk`, `Cancelled`, and the note `Renamed` (problems only), each with a sentence and no name in it (M44 1.5).

States: `Planning` (walk, count, check; then the room check) goes to `Copying` or `Stopped`; an unreadable entry in the plan may go to `Asking` first. `Copying` per item: make the top-level node under its name (C4), then per entry make it (C3), fill a file in chunks, close, check its size, set its mode; set each folder's mode when its entries are done; record the result. An unreadable source entry goes to `Asking` (unless the callback answers at once) and back to `Copying` on Continue. A stopping failure, a Stop answer or `Cancel` goes to `Ending` (C5's removal, C14's folder modes, C19's `Sync`), then `Stopped` or `Cancelled`; a finished job ends with `Sync` and `Done`. Every file handle is closed before `Asking` and `Ending`, and in every final state. The job holds at most one source file, one destination file and one folder listing open.

A file whose read count differs from the planned size (it changed while copied) is `Changed`: its copy is removed (C5), the entry skipped and reported.

### Names on the destination

`NameFits(name, VolumeKind)` is pure. FAT16: printable ASCII, at most 63 bytes, none of `" * / : < > ? \ |`, not ending in a dot or a space (to check against the FAT core's own test before building, V3). Other kinds: M44's `ValidName` (`operations.cpp`). A source name that does not fit is `NameNotAllowed` in the plan. Inside a folder the job made, `Exists` can only come from FAT16's case-blind names (`B` and `b` copied into one folder) or from another program: C4's rule applies there too, and the entry gets a `Renamed` note in the problems (nothing is lost).

### Crash and eject: what is left at each point

| Point | Left on the destination |
|---|---|
| Before the first create | Nothing |
| Writing a file | That file under its final name, part of its data, mode `0600` |
| Building a folder | The folder under its final name, mode `0700`, with the entries made so far |
| A file whole | The file with its mode; on ext2 the data are on disk after the next 5 s write-back or the job's `Sync` |
| Cancelled, a Stop answer or a stopping failure | Every finished file, every folder and link made, folders with their modes (C14); the file in progress removed, or named in its result if that failed |
| The destination drive pulled | Nothing can be removed; FAT16 writes go through at once, so the stick holds the part written, the file in progress included; the result names it |
| The source drive pulled | Reads give `Io`: the file in progress is removed, and the job stops at once with `DriveGone` and no question (Q2) |
| A crash or power loss | As at the point reached; a partial file keeps its final name. No later run looks for it |

## Invariants

- **I1.** The job never replaces, writes into, changes the mode of or removes a node it did not create: data go only into files it created with `O_CREAT | O_EXCL`, every create refuses a taken name in the kernel's own call, and no name is checked first and then used.
- **I2.** A file counts as copied only when every byte was written, its close gave no error and the bytes read equal the planned size. A file that fails does not stay under its name, unless its removal was refused or did not match (then it is in the result's `left`).
- **I3.** The job removes only its file in progress, matched by `lstat` (volume, node, kind) just before, against the identity its own create returned. It never removes a folder, a link or a finished file. Files' other entry points still never unlink: M44 I12 as amended by O3 reads "Files unlinks only in `DeleteNow`, through `trash empty`, and in the copy job's removal of its own file in progress (I3 of `files-copy.md`)"; M45 I7 the same.
- **I4.** No link is followed: sources by `lstat`, files opened with `O_NOFOLLOW` and checked by `fstat`, links made from `readlink`'s text, folders entered only when `lstat` says folder and the identity matches.
- **I5.** Nothing is written inside a source folder: the destination and every folder above it differ from each source folder by text and by identity, the plan never enters the destination, and the plan is whole before the first write.
- **I6.** Every `Step` ends: at most 64 KiB of data or 8 name operations, 64 `lstat` calls and 256 names in the plan, 8 name operations while ending, no call after `CopyAsk` and none while `Asking`. A job reaches a final state within a bounded number of steps after any failure, Stop answer or `Cancel`.
- **I7.** Nothing is written to a read-only destination, a protected place, or a volume the plan does not fit.
- **I8.** Only regular files, folders and links are read or made; other nodes are never opened.
- **I9.** At most one source file, one destination file and one listing are open; none while `Asking` and none in a final state.
- **I10.** Every item has a result: whole, made in part (with its failure or skipped count), skipped (with its failure) or not reached; a file in progress that stayed is named in `left`.
- **I11.** Set-ID and sticky bits are never copied.
- **I12.** A question is asked only for an unreadable source entry. One answer covers that entry only. No destination call runs between the question and its answer.

## Tests

`tests/unit/user/apps/files_copy_tests.cpp` (tags `files`, `copy`). `files_fake.h` gains: the additions to `OperationFiles`, with handles for files; a free-bytes quota per volume (`NoSpace` past it), a volume kind and a read-only flag; `pull_volume_at` (from call N every call on that volume gives `Io`); case-blind lookups and creates on a `Fat16` volume; records of every opened path, made node and unlinked path; and a hook after each call (`after_call`) besides `after_lstat`. Each test checks I3 at the end: `unlinked` holds only files the job created, and every node that existed before the job is unchanged.

- **T1.** A file into another folder: 0 bytes, 1 byte, exactly 64 KiB, 200 KiB + 1; the bytes equal, mode `0640` kept, `04755` becomes `0755`; the result names the file, `whole`.
- **T2.** Names: `a.txt` taken gives `a copy.txt`, then `a copy 2.txt`; `.bashrc copy`, `Makefile copy`, `x copy` for a folder and for a link; 999 taken gives `TooMany` for that item; a 63-character FAT16 name shortened to fit; a copy into the source's own folder. No `Lstat` of a candidate name before its create.
- **T3.** No overwrite: the hook makes the target name (a file, a folder, a dangling link) just before each create; the existing node is unchanged (bytes, node, mode) and the copy takes the next name. A FAT16 `A.TXT` blocks `a.txt`.
- **T4.** A folder tree, depth 3: files, empty folders, links, a `0555` folder with contents; every node made by an exclusive create under its final name; each file's mode set after its close, each folder's after its entries, deepest first.
- **T5.** Limits: 65 levels gives `TooDeep`, 10 001 entries `TooMany`, a 1024-byte path `NameTooLong`; nothing created.
- **T6.** Into itself: the destination is the folder, a subfolder, a subfolder reached by a link, a subfolder named in other case on FAT16; refused, nothing created. Allowed: the source's parent (gives `x copy`), a link to a folder pasted into that folder.
- **T7.** Links: absolute, relative, dangling, pointing out of the tree, a link to itself; the copy's target text is the same; no `OpenRead`, `ReadFile` or listing reached a link's path. Onto FAT16: each is `NoLinksHere`, the rest copied, no question.
- **T8.** A FIFO (`Other`) is skipped and never opened; a file swapped for a FIFO or a link between plan and copy is `Changed` by `OpenRead`'s identity, no question.
- **T9.** A subject replaced after the listing is `Changed`, nothing written; one item given twice is copied once; a file that grows during the copy is `Changed`, its copy removed, the files before it stay.
- **T10.** A read-only destination is refused before any call that writes; `ReadOnly` in the middle stops, the file in progress is removed and the results are right.
- **T11.** Room: a plan larger than the free bytes is refused, nothing written; free bytes lowered by the hook after the first item stop the job with `NoSpace` before the next write; `NoSpace` from a write stops, the file in progress is removed, finished files and the folders made stay.
- **T12.** The destination volume pulled at each call of a run in turn: the job ends within the bound of I6, no call touches the pulled volume after the failed removal, the result names the file left. The source volume pulled: the file in progress is removed, then the job stops at once with `DriveGone` and no question (Q2).
- **T13.** The question: `Denied` on one file asks once, with the item and relative path; Continue gives a folder made with `skipped` 1 and the rest copied; Stop gives `Stopped` with finished files kept and no partial file; `Later` keeps the job `Asking` over several `Step` calls with no call to the fake, until `Answer`. Two unreadable files ask twice (Continue is not remembered). `Denied` on a listing in the plan asks before anything is written; Continue leaves that folder out. No callback: the answer is `Stop`.
- **T14.** Destination problems: `Denied` on a create, the trash, `/system`, a destination that is gone; each refused or stopped with no question, the file in progress removed. Other source problems: a mount point inside a folder is left out (`OtherDisk`, no question, not made); sources under `/proc` and `/dev` are refused; `/system` is allowed.
- **T15.** Cancel after every step k of a run with three items, also while `Asking`: finished files whole, no partial file, folders made keep their source modes, final state `Cancelled` within the bound.
- **T16.** Every call fails in turn, with each of `Other`, `Io`, `NoSpace`, `Denied`, once with every answer `Continue` and once `Stop`: I1 to I3, I9 and I12 hold, the job ends, and a partial file stays only when its own `lstat` or `Unlink` was the call that failed (and then it is in `left`).
- **T17.** Step bounds: the fake counts bytes, name operations, `lstat` calls and names per step; none passes C15, and no call follows `CopyAsk` in its step.
- **T18.** Progress: monotonic, `bytes_total` the sum of the plan, `Done` at equal numbers.
- **T19.** FAT16 names: non-ASCII, 64 characters, a `:`; `NameNotAllowed`. `B` and `b` in one folder: the second is `b copy`, noted `Renamed`.
- **T20.** Real folder (`HostFiles`, `/tmp`): `CreateExclusive` on an existing file and on a dangling link gives `Exists` and leaves both unchanged; `ReadChunk`, `WriteChunk`, `ReadLink`, `MakeLink`, `SetMode` round trips; `Volume` answers for `/tmp`. With the job: a file, a tree with a link, mode kept, a clash (the existing file's bytes unchanged), into itself, a `0555` destination (`Denied`, stopped), `Cancel` mid-file leaves no partial file.
- **T21.** The file list codec: round trip, 64 lines and 16 KiB accepted, more refused; a relative path, `..`, a control character, a bad number, a missing newline: the whole text refused.
- **T22.** Removal by identity: the hook replaces the file in progress with another file of the same name before a stopping failure; that file is not removed and its path is in `left`.

## Mutations

At most two per step (`CLAUDE.md`); each step below names its own.

- **M1.** Overwrite: `HostFiles::CreateExclusive` opens with `O_TRUNC` instead of `O_EXCL`. Caught by T20.
- **M2.** Overwrite in the engine: on `Exists` from a create, `Unlink` the name and create it again. Caught by T2, T3.
- **M3.** Into itself: drop the identity walk of C9. Caught by T6 (the case-blind FAT16 subfolder and the link).
- **M4.** Partial file left: skip C5's removal of the file in progress. Caught by T9, T11, T12, T15, T16.
- **M5.** A node not its own removed: drop the `lstat` identity match before `Unlink`. Caught by T22.
- **M6.** Link followed: open sources without the kind check, or `Stat` with `follow`. Caught by T7, T8.
- **M7.** Continue for all: keep the first Continue and ask no more. Caught by T13.

## The clipboard type for U4

U4 needs to carry a list of files from one Files process to another (two windows are two processes). The type is M45 1.2's Files kind (O9), so that M45's drag and drop later reuses it:

```cpp
struct FileListEntry
{
    uint64_t volume = 0;
    uint64_t node = 0;
    std::string path;             // absolute and normal (Trash::NormalAbsolutePath)
};

// Lines "VOLUME:NODE PATH\n", decimal numbers; at most 64 lines and 16 KiB.
std::string EncodeFileList(const std::vector<FileListEntry>& entries);
// False, with nothing kept, for anything else: the whole text is refused.
bool DecodeFileList(std::string_view text, std::vector<FileListEntry>* entries);
```

A path with a control character cannot be written into the list; Copy says so (`BadName`) instead of putting part of the selection on the clipboard. At Paste, each entry becomes a `Subject` (folder and name from the path; `shown` from `lstat`, which must give the entry's volume and node, M45 I5). The codec is pure, in `src/user/ui/file_list.{h,cpp}` (the toolkit, since Terminal and Notes take the kind in M45), built and tested in U3 (T21). How the kind travels (a kind byte on `ClipboardSet` and `ClipboardData`, M45 A2a's `Slot`) is U4's design.

## What U4 takes from U3

- `Operations::Copy` with a `CopyAsk` that answers `Later`; the progress row reads `Progress()`, shows `Question()` as Continue and Stop buttons and calls `Answer`; Cancel calls `Cancel()`.
- The results and problems as a report after the job; `left` and `OtherDisk` notes in words.
- The codec for Copy and Paste.

## Departures from M45 1.4

- Keep Both only, as `name copy` (the plan's U3); no Replace, Skip or "for all" question for a name clash.
- No temporary names at all: each node under its final name with an exclusive create, as Finder does (O1). M45's `.NAME.PID.part` beside each file does not fit FAT16 for a name of 63 characters, and the rename it needs is gone.
- 10 000 entries, not 100 000: the plan is kept in memory (about 1 MB at 10 000).
- The question is Continue or Stop for an unreadable source entry only, with no "for all" (O7); a destination problem stops without a question.
- The file in progress is removed by the job itself, not through `DeleteNow` (which does not exist): O3.

## To verify before building

- **V1.** FAT16 node numbers: unique and stable for folders while mounted (C9's identity walk, C5 and D18 rely on them); also stable for a file between its create and its removal.
- **V2.** What a read or write on a pulled USB disk returns (`EIO`, `ENODEV` or `ENXIO`), and how long it blocks: a blocked call cannot be cancelled and holds the window that long.
- **V3.** The FAT core's name rules (characters, trailing dot and space), so `NameFits` matches them.
- **V4.** `statvfs`'s `f_frsize` on FAT16 is the cluster size.
- **V5.** FAT16's create, `mkdir` and `symlink` give `EEXIST` for a name that differs only in case (C4, T3).

## Files and steps

- `src/user/apps/files/copy.{h,cpp}` (new): `CopyJob`, the plan, the question, `CopyName`, `NameFits`.
- `src/user/apps/files/operations.{h,cpp}`: `Operations::Copy`, the new `Failure` values and sentences.
- `src/user/apps/files/file_info.h`: the `OperationFiles` calls, `VolumeKind`, `VolumeInfo`; `host_files.{h,cpp}`: their libc side.
- `src/user/desktop/trash/trash.h`, `system_files.cpp`: the new `Error` values and their `errno` mapping.
- `src/user/ui/file_list.{h,cpp}` (new): the codec.
- `tests/unit/user/apps/files_fake.h`, `files_copy_tests.cpp` (new), `files_real_tests.cpp`, `files_operations_tests.cpp`; `tests/unit/user/ui/file_list_tests.cpp` (new).

U1 edits `places`, `model` and `view`; only `files_fake.h` may be shared, so U3 adds to it at the end of the file.

## U3 steps

Three workers in order (U3c touches no file of U3a or U3b except the two `CMakeLists.txt`, so it may also go first).

**U3a. Host side and fake.** Files:
- `src/user/desktop/trash/trash.h` (`Error` values), `src/user/desktop/trash/system_files.cpp` (`FromErrno`);
- `src/user/desktop/trash/trash.cpp`, `src/user/apps/files/operations.cpp`, `src/user/apps/files/view.cpp` (each switch over `Trash::Error` checked, behaviour unchanged);
- `src/user/apps/files/file_info.h` (the additions, `VolumeKind`, `VolumeInfo`);
- `src/user/apps/files/host_files.{h,cpp}` (libc side, `errno` mapping);
- `tests/unit/user/apps/files_fake.h` (the additions and the fault injection listed under Tests);
- `tests/unit/user/apps/files_real_tests.cpp` (T20, `HostFiles` part).

Tests: T20 host part; the existing `[files]` and trash tests pass unchanged. Mutation: M1.

**U3b. The engine.** Files:
- `src/user/apps/files/copy.{h,cpp}` (new);
- `src/user/apps/files/operations.{h,cpp}` (`Failure` values, `Describe`, `Operations::Copy`);
- `src/user/CMakeLists.txt` (`apps/files/copy.cpp` in `featheros_user_support`), `tests/unit/CMakeLists.txt` (the source and the test);
- `tests/unit/user/apps/files_copy_tests.cpp` (new): T1 to T19, T22;
- `tests/unit/user/apps/files_operations_tests.cpp` (the `Describe` list takes the new values);
- `tests/unit/user/apps/files_real_tests.cpp` (T20, job part); `files_fake.h` only if a test needs more.

Tests: `featheros_unit_tests "[copy]"`, then `"[files]"`. Mutations: M4 and M3 (the plan's "partial file left" and "loop into itself"; overwrite is M1 of U3a).

**U3c. The clipboard codec.** Files:
- `src/user/ui/file_list.{h,cpp}` (new);
- `tests/unit/user/ui/file_list_tests.cpp` (new): T21;
- `src/user/CMakeLists.txt` (`ui/file_list.cpp`), `tests/unit/CMakeLists.txt` (the source and the test).

Tests: T21. No mutation (pure, not a write path).

## The questions as asked

O1 temporary name per top-level item; O2 what Cancel of a folder copy removes; O3 amend M44 I12; O4 the gap between the name check and `rename`; O5 modes kept, times not; O6 links onto FAT16 skipped; O7 source problems skip, destination problems stop, no question; O8 no sweep of old temporary names; O9 the clipboard kind; O10 the limits of C16; O11 `sync` at the end; O12 no crossing into another volume inside a folder. The answers follow.

## Open questions

- **Q1.** After `Cancel` or a stop, do the folders the job made get their source's modes (C14 as written: they look like the source, a `0555` one cannot be filled later), or stay `0700` (private, plainly unfinished)?
- **Q2.** A pulled source drive makes every remaining entry unreadable. Ask once per entry as O7 says, or stop the job without a question when the source volume itself is gone (`Io` and `lstat` of the item's top fails)?
- **Q3.** Which entry problems ask and which are only reported: this design asks for `Denied` and `Io` on a source, and only reports `Changed`, `Special`, `NameNotAllowed` (a name FAT16 cannot hold), `TooLarge` (4 GiB on FAT16) and `TooMany` names, by analogy with O6. Confirm, or ask for some of them too.
- **Q4.** A mount point inside a copied folder is left out (O12). Note it in the report (`OtherDisk`, as written) or leave it out silently, as Finder does?

## Owner decisions (2026-12-11)

Finder was tested on a FAT image (macOS 26): it writes each file under its final name, copies symlinks as links, never follows them, and leaves out a volume mounted inside a copied folder.

- O3: I12 amended (yes). O4: race closed by the no-replace rename (syscall 45 flags). O5: modes kept, times not. O9: see the clipboard section. O10/O11: limits and the end-of-job sync accepted.
- O1 (changed): no temporary names. Each file is created under its final name with `O_CREAT|O_EXCL`; this design's temp-name and rename steps (C-decisions on `.featheros-copy-*`) are dropped. The copy engine no longer needs the no-replace rename; the trash (D7) still does.
- O2 (changed): Cancel and a failed file delete only the file in progress (a node this job made, verified by `lstat` identity); finished files stay.
- O6: a symlink onto a volume that cannot hold links is skipped and reported.
- O7 (changed): an unreadable source item asks Continue or Stop (a question in the progress window; Continue applies to this item only, no "all" option); a destination error (full, removed, read-only) stops the job.
- O8: no sweep (moot: no temporary names).
- O12: a folder copy does not cross into another volume, `/proc` or `/dev`; the mount point itself is left out.

C, I, T and M above were revised to match on 2026-12-11.

### Answers to the open questions (2026-12-11)

- Q1: after Cancel the folders already made get the source's modes.
- Q2: when the source drive is pulled, the job stops at once with one error (no question per entry).
- Q3: only an unreadable file or folder asks Continue or Stop; skipped links and entries over the limits are listed in the final report without a question.
- Q4: the final report names a left-out mount point (one line, "another volume").

### As built, U3b (2026-12-11)

- Q2: a source `Io` makes the job `Lstat` the item's top path. If that fails, the job stops with `DriveGone` and asks nothing. If it succeeds (one unreadable file on a live drive), the question is asked with `DriveGone`.
- Verified by reading the code: V1 (a FAT16 file's node is its entry's place, a folder's its first cluster, so the identity of a file holds from create to removal unless a rename moves it), V3 (`NameFits` matches `IsValidName`), V4 (`CoreDriver::Counts` gives the cluster size as `block_size`, which `statvfs` returns as `f_frsize`), V5 (`Fat16Filesystem::Create` and `Mkdir` look the name up case-blind first and give `Exists`; `symlink` is not supported on FAT16).
- V2: the host adapter maps `EIO`, `ENXIO` and `ENODEV` to `Io`, and a dead driver gives `Io`. How long a call on a pulled disk blocks is not measured; it needs a real unplug.
- `EntryProblem` has an `item` field and `CopyJob::ProblemsTotal()` exists. Plan refusals (too deep, too many entries, a path too long, into itself found in the walk) end as a stopped job, not as a `Copy()` result.
