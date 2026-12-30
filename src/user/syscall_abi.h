#ifndef FEATHEROS_USER_SYSCALL_ABI_H
#define FEATHEROS_USER_SYSCALL_ABI_H

#include <stddef.h>
#include <stdint.h>

// Syscall numbers and result codes shared by the kernel and user programs.
// x86-64 passes the number in rax and arguments in rdi, rsi, rdx; AArch64 uses x8 and x0-x2.
namespace FeatherOS::User
{

enum class SyscallNumber : uint64_t
{
    Exit = 0,              // (status) -> does not return
    WriteCharacter = 1,    // (character) -> 0; printable ASCII or '\n'
    ReadLine = 2,          // (buffer, capacity, prompt) -> line length; foreground process only
    Spawn = 3,             // (command_line, flags, environment) -> process ID of the child
    Wait = 4,              // (process_id, status_pointer, flags) -> a WaitResult value
    ReadClock = 5,         // () -> current UTC time in nanoseconds since 1970-01-01
    ExtendHeap = 6,        // (signed increment) -> previous program break; 0 queries it
    Sleep = 7,             // (milliseconds) -> 0 after at least that long
    ReadUptime = 8,        // () -> milliseconds since the kernel's timer started
    CurrentCpu = 9,        // () -> index of the CPU running the caller
    Open = 10,             // (path, flags) -> file descriptor
    Read = 11,             // (descriptor, buffer, length) -> bytes read; 0 at end of file
    Write = 12,            // (descriptor, buffer, length) -> bytes written
    Close = 13,            // (descriptor) -> 0
    Seek = 14,             // (descriptor, offset, whence) -> the new offset, at most the size
    Remove = 15,           // (path) -> 0
    ReadDirectory = 16,    // (path, index, entry) -> 0; SyscallErrorNotFound past the end
    MakeDirectory = 17,    // (path) -> 0
    RemoveDirectory = 18,  // (path) -> 0; the directory must be empty
    ChangeDirectory = 19,  // (path) -> 0
    CurrentDirectory = 20, // (buffer, capacity) -> length of the working directory
    Shutdown = 21,         // (action) -> does not return; init and session leaders only
    Stat = 22,             // (path, status) -> 0
    StatDescriptor = 23,   // (descriptor, status) -> 0
    ProcessId = 24,        // () -> the caller's process ID
    ParentProcessId = 25,  // () -> the parent's process ID; 0 for init
    Duplicate = 26,        // (descriptor, target, flags) -> the new descriptor
    DescriptorFlags = 27,  // (descriptor, set, flags) -> the flags, after setting them if set
    Pipe = 28,             // (descriptors, flags) -> 0; stores the read end, then the write end
    ProcessGroup = 29,     // (process_id, or 0 for the caller) -> its process group
    ForegroundGroup = 30,  // (descriptor, set, group) -> the foreground group, after any set
    Kill = 31,             // (target, signal) -> 0; target as kill(2): a process, or a group
    SignalAction = 32,     // (signal, new_action, old_action) -> 0; either pointer may be null
    SignalMask = 33,       // (how, set) -> the previous blocked mask
    SignalReturn = 34,     // () -> resumes what a signal handler interrupted
    Pause = 35,            // () -> SyscallErrorInterrupted once a signal arrives
    TerminalSize = 36,     // (descriptor) -> rows in bits 32-63, columns in bits 0-31
    TerminalMode = 37,     // (descriptor, new_settings, old_settings) -> 0; either may be null
    ThreadCreate = 38,     // (entry, first, second) -> the new thread's ID
    ThreadExit = 39,       // (value) -> does not return; ends only the calling thread
    ThreadJoin = 40,       // (thread, value) -> 0 once the thread ended; stores its value
    ThreadId = 41,         // () -> the calling thread's ID; 1 for the main thread
    FutexWait = 42,        // (address, expected, milliseconds) -> 0 once woken; 0 ms waits forever
    FutexWake = 43,        // (address, count) -> how many waiters it woke
    ThreadDetach = 44,     // (thread) -> 0; its slot is freed once it ends, without a join
    Rename = 45,           // (from, to, flags) -> 0; replaces a file at to, within one filesystem
    Socket = 46,           // (family, type, protocol) -> a socket descriptor
    Bind = 47,             // (descriptor, address) -> 0
    SendTo = 48,           // (descriptor, message, flags) -> bytes sent; flags must be 0
    ReceiveFrom = 49,      // (descriptor, message, flags) -> bytes received; flags must be 0
    SetSocketOption = 50,  // (descriptor, option, value) -> 0
    NetworkSettings = 51,  // (new_settings, old_settings, changes) -> 0; either pointer may be 0
    Connect = 52,          // (descriptor, address) -> 0, for TCP once the connection is open
    Listen = 53,           // (descriptor, backlog) -> 0
    Accept = 54,           // (descriptor, address, flags) -> the next connection's descriptor
    ShutdownSocket = 55,   // (descriptor, how) -> 0
    SocketName = 56,       // (descriptor, address, peer) -> 0; the peer's address if peer is 1
    Poll = 57,             // (descriptors, count, milliseconds) -> how many have events
    SetClock = 58,         // (nanoseconds since 1970-01-01, UTC) -> 0
    FileStatusFlags = 59,  // (descriptor, set, flags) -> the open file's Open* flags, after any set
    GetSocketOption = 60,  // (descriptor, option, value) -> 0; stores the option's value at value
    CreateSession = 61,    // () -> the new session's ID, the caller's process ID
    SessionId = 62,        // (process_id, or 0 for the caller) -> its session
    TerminalControl = 63,  // (descriptor, request, argument) -> the request's result
    Mount = 64,            // (source, target, request) -> 0; request points to a MountRequest
    Unmount = 65,          // (target) -> 0
    LinkStat = 66,         // (path, status) -> 0; a final symbolic link describes itself (lstat)
    ReadLink = 67,         // (path, buffer, capacity) -> bytes stored, without a terminator
    SymbolicLink = 68,     // (target, path) -> 0; path, not followed, becomes a link to target
    Link = 69,             // (from, to) -> 0; a second name for a file, on the same filesystem
    ResolvePath = 70,      // (path, buffer, capacity) -> length of the path without links
    Sync = 71,             // () -> 0 once every mounted filesystem has written its changes
    ResourceLimit = 72,    // (resource, new_limits, old_limits) -> 0; either pointer may be null
    DeviceControl = 73,    // (descriptor, request, argument) -> the request's result
    Eject = 74,            // (disk name) -> 0 once its mounts are gone, it is flushed and stopped
    ReadMonotonic = 75,    // () -> nanoseconds since the kernel's timer started, finer than a tick
    MemoryMap = 76,        // (MemoryMapRequest*) -> address of the new mapping
    MemoryUnmap = 77,      // (address, length) -> 0
    MemoryObjectCreate = 78, // (flags) -> a descriptor for a new memory object of size 0
    Truncate = 79,           // (descriptor, length) -> 0; sizes a memory object once
    SocketPair = 80,         // (family, type with flags, pointer to two int32_t) -> 0
    SendMessage = 81,        // (descriptor, SocketMessageHeader*, flags) -> bytes sent
    ReceiveMessage = 82,     // (descriptor, SocketMessageHeader*, flags) -> bytes received
    Credentials = 83,        // (ProcessCredentials*) -> 0; the caller's own
    Restrict = 84,           // (rights) -> 0; the caller keeps the rights that are also in this
    SetUserIds = 85,         // (real, effective, saved; KeepId keeps one) -> 0
    SetGroupIds = 86,        // (real, effective, saved; KeepId keeps one) -> 0
    SpawnWith = 87,   // (command_line, SpawnRequest*, environment) -> process ID of the child
    ChangeMode = 88,  // (path, mode, flags) -> 0; mode at most 07777; ChangeNoFollow in flags
    ChangeOwner = 89, // (path, user | group << 32, flags) -> 0; KeepId leaves a half alone
    SetFileMask = 90, // (mask) -> the previous mask; mask at most 0777
    Access = 91,      // (path, wanted) -> 0; judged by the real ids; AccessRead|Write|Execute or 0
    // (path, DirectoryRead*) -> entries written; 0 is the end
    ReadDirectoryEntries = 92,
    FileChangeMode = 93,  // (descriptor, mode) -> 0; ChangeMode's rules for an open file
    FileChangeOwner = 94, // (descriptor, user | group << 32) -> 0; ChangeOwner's, for an open file
    // (path, FileTimeChange* or 0, flags) -> 0; flags: ChangeNoFollow
    SetFileTimes = 95,
    // (descriptor, FileTimeChange* or 0) -> 0; SetFileTimes' for an open file
    FileSetFileTimes = 96,
    GetRandom = 97, // (buffer, length, flags) -> bytes written (at most MaximumRandomRequest)
    Trace = 98,     // (request, process_id, TraceBlock*) -> 0
};
// The last number above. Whoever adds a syscall moves it: the rights table's static_assert
// (kernel/security/rights.cpp) and a unit test comparing it with this header refuse a table that
// does not decide the new number.
constexpr SyscallNumber LastSyscallNumber = SyscallNumber::Trace;

// Trace (docs/plans/debugger.md): a tracer controls a process it attached to, or a child it
// started traced (Security::MayTrace). Every request but
// TraceAttach needs the child traced by the caller; all but TraceAttach and TraceDetach need it
// stopped (SyscallErrorWouldBlock otherwise). The child stops like a job-control stop: Wait with
// WaitStopped reports it, with SignalTrap or the stop signal as the status.
enum class TraceRequest : uint64_t
{
    // Stops a running child, which becomes traced; SyscallErrorBusy if it already is.
    Attach = 1,
    // Untraces the child and lets it run.
    Detach = 2,
    // value: a signal to deliver on resuming, 0 for none.
    Continue = 3,
    // thread (0 or 1 for the main thread): buffer is a TraceRegisters.
    GetRegisters = 4,
    SetRegisters = 5,
    // address in the child, buffer in the caller, length at most MaximumTraceTransfer.
    ReadMemory = 6,
    WriteMemory = 7,
    // Like Continue, and the thread (0 or 1 for the main one) stops with SignalTrap after one
    // instruction. SyscallErrorBusy before the thread has a register frame.
    Step = 8,
    // The program's load bias (0 for a fixed-address image) as the return value.
    ImageBase = 9,
    // buffer receives up to length uint32_t thread IDs (1 is the main thread); returns the count.
    Threads = 10,
    // Whether the process is running, stopped or gone, for a tracer that is not its parent (it
    // gets no Wait report): returns a TraceState; value receives the stop signal or exit status.
    Status = 11,
    // Timer-tick sampling of a process the caller may trace (it need not be stopped or traced;
    // MayTrace decides): ProfileStart clears the ring and samples that process, ProfileStop ends
    // it; ProfileStart returns the program's load bias. ProfileRead: address is the first sequence
    // wanted, buffer receives up to length bytes of whole ProfileRecords (at most
    // MaximumProfileTransfer); returns the record count, and value receives the sequence the next
    // record will have. The kernel holds one profile.
    ProfileStart = 12,
    ProfileStop = 13,
    ProfileRead = 14,
};

constexpr uint64_t MaximumProfileTransfer = 65536;

enum TraceState : uint64_t
{
    TraceRunning = 0,
    TraceStopped = 1,
    TraceGone = 2,
};

// address of Continue and Step: only the thread in `thread` runs; the other threads stay held.
constexpr uint64_t TraceOnlyThread = 1;

// value of WriteMemory: also write pages the program maps read-only (its text), for breakpoints.
constexpr uint64_t TraceForce = 1;

constexpr uint64_t MaximumTraceTransfer = 4096;
// SpawnTraced is a bit of the flags of Spawn and SpawnWith: the child is traced by its parent and
// stops before its first instruction. TraceGetRegisters is then SyscallErrorBusy until the child
// has run and stopped again; its memory can be read and written.
constexpr uint64_t SpawnTraced = 1U << 8;

struct TraceBlock
{
    uint64_t address;
    uint64_t buffer;
    uint64_t length;
    uint64_t value;
    uint32_t thread;
    uint32_t reserved;
};
static_assert(sizeof(TraceBlock) == 40, "the kernel and the debugger share TraceBlock");

// One array for both architectures; unused entries are 0 and ignored by SetRegisters.
constexpr uint32_t TraceRegisterSlots = 34;
constexpr uint32_t TraceRegisterCountX86_64 = 18;
constexpr uint32_t TraceRegisterCountAArch64 = 34;
struct TraceRegisters
{
    uint64_t values[TraceRegisterSlots];
};
// x86-64: rax, rbx, rcx, rdx, rsi, rdi, rbp, rsp, r8 to r15, rip, rflags.
enum TraceRegisterX86_64 : uint32_t
{
    TraceRax,
    TraceRbx,
    TraceRcx,
    TraceRdx,
    TraceRsi,
    TraceRdi,
    TraceRbp,
    TraceRsp,
    TraceR8,
    TraceR9,
    TraceR10,
    TraceR11,
    TraceR12,
    TraceR13,
    TraceR14,
    TraceR15,
    TraceRip,
    TraceRflags,
};
// AArch64: x0 to x30 at their numbers, then sp, pc, pstate.
constexpr uint32_t TraceAArch64Sp = 31;
constexpr uint32_t TraceAArch64Pc = 32;
constexpr uint32_t TraceAArch64Pstate = 33;

constexpr uint64_t MaximumRandomRequest = 4096;
constexpr uint64_t RandomNonBlocking = 1;
constexpr uint64_t RandomDevice = 2;

// Rights (docs/design/security.md 3): a 64-bit mask of which kernel services a process may use,
// 14 bits used, in the order of the design's table.
constexpr uint64_t RightIdentity = 1ULL << 0;
constexpr uint64_t RightElevate = 1ULL << 1;
constexpr uint64_t RightSignal = 1ULL << 2;
constexpr uint64_t RightMount = 1ULL << 3;
constexpr uint64_t RightNetAdmin = 1ULL << 4;
constexpr uint64_t RightNetClient = 1ULL << 5;
constexpr uint64_t RightNetServer = 1ULL << 6;
constexpr uint64_t RightTime = 1ULL << 7;
constexpr uint64_t RightPower = 1ULL << 8;
constexpr uint64_t RightSeat = 1ULL << 9;
constexpr uint64_t RightService = 1ULL << 10;
constexpr uint64_t RightIpc = 1ULL << 11;
constexpr uint64_t RightSound = 1ULL << 12;
// Pages: spawn a child with a page limit above DefaultPageLimit (up to MaximumPageLimit); no other
// power of Identity.
constexpr uint64_t RightPages = 1ULL << 13;
constexpr uint64_t RightCount = 14;
constexpr uint64_t RightsAll = (1ULL << RightCount) - 1;

constexpr uint32_t MaximumGroups = 4;
constexpr uint32_t MaximumViewEntries = 16;
// SetUserIds and SetGroupIds keep the id that has this value.
constexpr uint32_t KeepId = 0xFFFFFFFF;
// SetUserIds and SetGroupIds with this bit in `real` and the id below KeepId in its low 32 bits,
// the other two arguments 0, are POSIX's setuid and setgid: the kernel decides on one snapshot
// whether the caller may change all three (effective uid 0 with Identity) or only the effective id
// (to one of its own). libc cannot decide that itself without a read and a write another thread
// can come between.
constexpr uint64_t SetIdsPosix = 1ULL << 32;

// ProcessCredentials::flags and PeerCredentials::flags.
constexpr uint32_t CredentialConfined = 1U << 0;
constexpr uint32_t CredentialPair = 1U << 1;
constexpr uint32_t CredentialSetId = 1U << 2;

constexpr uint32_t ViewRead = 1U << 0;
constexpr uint32_t ViewWrite = 1U << 1;
constexpr uint32_t ViewExecute = 1U << 2;
// docs/design/folder-grants.md 3: a hide entry (this bit alone) makes what it holds Outside, except
// what a lift entry (rwx plus this bit) strictly inside it holds.
constexpr uint32_t ViewHide = 1U << 3;
constexpr uint32_t ViewLift = 1U << 4;
constexpr uint32_t ViewAccessBits = ViewRead | ViewWrite | ViewExecute;

constexpr bool ValidViewAccess(uint32_t access)
{
    return access == ViewHide ||
           ((access & ViewAccessBits) != 0 && (access & ~(ViewAccessBits | ViewLift)) == 0);
}

// What Credentials stores: the effective ids, the real and the saved ones, and the rights that
// checks see.
struct ProcessCredentials
{
    uint32_t user;
    uint32_t group;
    uint32_t real_user;
    uint32_t real_group;
    uint32_t saved_user;
    uint32_t saved_group;
    uint32_t group_count;
    uint32_t file_mask;
    uint32_t groups[MaximumGroups];
    uint64_t rights;
    uint32_t flags;
    uint32_t view_count;
};
static_assert(sizeof(ProcessCredentials) == 64, "the kernel and the C library share it");

struct ViewEntry
{
    uint64_t path;
    uint32_t access;
    uint32_t reserved;
};
static_assert(sizeof(ViewEntry) == 16, "the kernel and the C library share ViewEntry");

// SpawnWith's request. The bits of flags that follow SpawnBackground, SpawnSessionLeader and
// SpawnSetGroup (whose group is in bits 32-63) say which fields count; a field whose bit is clear
// must be 0, as must the bits 9 to 31 of flags (SyscallErrorInvalidArgument). SpawnSetView needs
// view, the address of view_count (1 to MaximumViewEntries) ViewEntry records whose reserved field
// is 0 and whose access is 1 to 7; each path is absolute, resolved as the caller (its own error for
// one the caller cannot name, ENOENT included), and the child's view must lie within the caller's
// (SyscallErrorNotPermitted); neither field may be set without the flag. user, group and every
// group are below KeepId; group_count is at most MaximumGroups and the groups after it are 0;
// file_mask is at most 0777; rights holds no bit at or above RightCount (SyscallErrorNotPermitted
// for one the caller lacks); descriptors is at most MaximumDescriptorLimit: the child gets only the
// open descriptors numbered below it, 0 of them for 0. page_limit needs no flag: 0 gives the
// child DefaultPageLimit pages; up to that anyone may ask, above it only a caller with
// RightIdentity (SyscallErrorNotPermitted), and above MaximumPageLimit nobody
// (SyscallErrorInvalidArgument). The limit is the child's alone, never inherited. reserved is 0.
constexpr uint64_t SpawnSetIdentity = 1U << 3;
constexpr uint64_t SpawnSetRights = 1U << 4;
constexpr uint64_t SpawnSetView = 1U << 5;
constexpr uint64_t SpawnLimitDescriptors = 1U << 6;
constexpr uint64_t SpawnSetDirectory = 1U << 7;

struct SpawnRequest
{
    uint64_t flags;
    uint32_t user;
    uint32_t group;
    uint32_t group_count;
    uint32_t file_mask;
    uint32_t groups[MaximumGroups];
    uint64_t rights;
    uint64_t view;
    uint32_t view_count;
    uint32_t descriptors;
    uint64_t working_directory;
    uint32_t page_limit;
    uint32_t reserved;
};
static_assert(sizeof(SpawnRequest) == 80, "the kernel and the C library share SpawnRequest");

// The user and group a SocketPair end reports: the pair proves nothing about who holds the other
// end.
constexpr uint32_t PeerUnknownId = 0xFFFFFFFF;

// user and group are the effective ids, rights those checks saw, flags CredentialConfined,
// CredentialPair or CredentialSetId.
struct PeerCredentials
{
    uint64_t process;
    uint64_t rights;
    uint32_t user;
    uint32_t group;
    uint32_t flags;
    uint32_t real_user;
};
static_assert(sizeof(PeerCredentials) == 32, "the kernel and the C library share it");

// Spawn flags. A child inherits every descriptor that is not close-on-exec, and joins its
// parent's session and process group; its group takes the controlling terminal if the parent's
// group has it, but a background child's never does. SpawnSetGroup puts the child in the group in
// bits 32-63 instead, or in a new group of its own when those are 0; the group must be the
// caller's or hold one of the caller's children. SpawnSessionLeader starts a new session and
// group led by the child, and since no program runs between fork and exec here, the child takes
// the terminal at its descriptor 0 as its controlling terminal if no session has it, as if it had
// opened it. A session leader's descendants form Ctrl+C jobs, and the leader itself is never
// interrupted.
constexpr uint64_t SpawnBackground = 1U << 0;
constexpr uint64_t SpawnSessionLeader = 1U << 1;
constexpr uint64_t SpawnSetGroup = 1U << 2;
constexpr uint64_t SpawnGroupShift = 32;
// Spawn's command line starts with the program: a name without '/' is a file in /system, and
// anything else a path, relative to the caller's working directory. Any regular file may be
// tried; one that is not a program fails with SyscallErrorNotExecutable, and one whose segments
// need more pages than a process may have with SyscallErrorNoMemory.
// Shutdown actions.
constexpr uint64_t ShutdownPowerOff = 0;
constexpr uint64_t ShutdownRestart = 1;
// Wait flags: return SyscallErrorWouldBlock instead of blocking while the child runs, and also
// report a child that stopped or continued since the last report.
constexpr uint64_t WaitNoHang = 1U << 0;
constexpr uint64_t WaitStopped = 1U << 1;
constexpr uint64_t WaitContinued = 1U << 2;
// What Wait reports. Exited reaps the child and stores its exit status; Stopped stores the
// signal that stopped it, and Continued stores 0.
constexpr uint64_t WaitResultExited = 0;
constexpr uint64_t WaitResultStopped = 1;
constexpr uint64_t WaitResultContinued = 2;
// Seek origins; the offset is signed and added to the origin.
constexpr uint64_t SeekFromStart = 0;
constexpr uint64_t SeekFromCurrent = 1;
constexpr uint64_t SeekFromEnd = 2;

// Spawn's environment is "NAME=value" strings, each with its terminator, then an empty string.
// A null pointer gives the child an empty environment.
constexpr uint64_t MaximumEnvironmentSize = 16384;
// Threads per process, the main thread included. A new thread starts at entry with its first
// argument pointing to {first, second} at the top of its own stack; past the limit ThreadCreate
// fails with SyscallErrorWouldBlock.
constexpr uint64_t MaximumThreads = 16;
// Each thread's stack region, in pages; the lowest page is an unmapped guard, and the rest grow on
// demand.
constexpr uint64_t StackRegionPages = 2048;
constexpr uint64_t MaximumEnvironmentVariables = 128;

// Paths are absolute ("/home/notes.txt") or relative to the process's working directory, which
// starts as its parent's ("/home" for the shell). "/" is the disk; "/system" is the read-only
// initramfs. Symbolic links are followed anywhere in a path, across mounts, at most
// MaximumSymbolicLinks times (SyscallErrorLoop past that), and ".." after one leads to the parent
// of its target. Open, Stat, ChangeDirectory, ReadDirectory, Spawn and Mount follow a link in the
// last component too; LinkStat, ReadLink, Remove, RemoveDirectory, MakeDirectory, Rename,
// SymbolicLink and Link (its from, as on Linux) act on the link itself. The working directory is
// kept without links.
constexpr uint64_t MaximumSymbolicLinks = 40;
constexpr uint64_t OpenRead = 1U << 0;
constexpr uint64_t OpenWrite = 1U << 1;
// With OpenWrite: create the file if it is missing, or empty it if it exists.
constexpr uint64_t OpenCreate = 1U << 2;
constexpr uint64_t OpenTruncate = 1U << 3;
// With OpenWrite: every write goes to the end of the file.
constexpr uint64_t OpenAppend = 1U << 4;
// The descriptor is not passed to children.
constexpr uint64_t OpenCloseOnExec = 1U << 5;
// Calls that would wait fail with SyscallErrorWouldBlock instead. The flag belongs to the open
// file, so descriptors that share it through Duplicate or Spawn share the flag too. FileStatusFlags
// changes it and OpenAppend, except on terminals, which always wait.
constexpr uint64_t OpenNonBlocking = 1U << 6;
// A session leader without a controlling terminal takes the first terminal it opens, unless it
// passes this flag.
constexpr uint64_t OpenNoControllingTerminal = 1U << 7;
// A symbolic link in the last component fails with SyscallErrorLoop instead of being followed.
constexpr uint64_t OpenNoFollow = 1U << 8;
// With OpenCreate: a name that exists, whatever it is, a dangling link too, is
// SyscallErrorExists, decided under the volume's lock.
constexpr uint64_t OpenExclusive = 1U << 9;
// Rename flag: any entry that answers to the target, a dangling link or an empty folder too, is
// SyscallErrorExists, decided under the volume's lock, and nothing is replaced. Other bits are
// SyscallErrorInvalidArgument.
constexpr uint64_t RenameNoReplace = 1U << 0;
// A symbolic link anywhere in the path, the last component included, fails with
// SyscallErrorLoop, after the checks that decide whether the caller may look at it.
constexpr uint64_t OpenNoLinks = 1U << 10;
// Open's third argument and MakeDirectory's second: 0 is 0666 (0777), else ModeGiven plus the
// permission bits (at most 07777; only 0777 of them are kept, less the file mask). Anything else
// is SyscallErrorInvalidArgument.
constexpr uint64_t ModeGiven = 0x10000;
// ChangeMode and ChangeOwner act on a final symbolic link itself instead of following it
// (ChangeMode then fails with SyscallErrorOperationNotSupported).
constexpr uint64_t ChangeNoFollow = 1;
// Access' second argument: any of them, or 0 for existence; anything else is
// SyscallErrorInvalidArgument. Execute is also refused on a noexec mount, and Write on a read-only
// one with SyscallErrorReadOnly.
constexpr uint64_t AccessExecute = 1;
constexpr uint64_t AccessWrite = 2;
constexpr uint64_t AccessRead = 4;
// PATH_MAX: a path, its terminator included, as a program passes it and once it is resolved
// against the working directory; longer ones fail with SyscallErrorNameTooLong. NAME_MAX: one
// component, without its terminator.
constexpr uint64_t MaximumPathLength = 1024;
constexpr uint64_t MaximumNameLength = 255;
// Mount's third argument: the filesystem type's name, and MountReadOnly or 0. A filesystem that
// refuses writes, such as an ext2 volume that was not cleanly unmounted, mounts read-only anyway.
// With MountRemount only the target, MountReadOnly, MountNoExecute and MountSetuid count (source
// and type may be null): the mount at target changes its mode and sets those two as given, so a
// remount without them clears them. MountNoExecute: programs do not run from the mount.
// MountSetuid: setuid bits count there; only ext volumes, and not with MountOwner. MountOwner: the
// request is a MountOwnerRequest, and every node of the volume belongs to owner, with fixed modes
// and no stored owner or mode counting; reserved is 0. Other flags are SyscallErrorInvalidArgument.
struct MountRequest
{
    uint64_t type;
    uint64_t flags;
};
struct MountOwnerRequest
{
    uint64_t type;
    uint64_t flags;
    uint32_t owner;
    uint32_t reserved;
};
constexpr uint64_t MountReadOnly = 1U << 0;
constexpr uint64_t MountNoExecute = 1U << 3;
constexpr uint64_t MountRemount = 1U << 5;
constexpr uint64_t MountOwner = 1U << 16;
constexpr uint64_t MountSetuid = 1U << 17;
static_assert(sizeof(MountRequest) == 16, "the kernel and the C library share MountRequest");
static_assert(sizeof(MountOwnerRequest) == 24, "MountOwner's request is 24 bytes");
// Descriptors 0-2 start as the console, unless the parent passed other files there. The console
// is a terminal: in its default mode a read returns one line, ending in '\n'. On a process's
// controlling terminal only the foreground group may read or change the mode: another group's
// read sends it SIGTTIN, and its change SIGTTOU, failing with SyscallErrorInterrupted (restarted
// once the group continues), or SyscallErrorInputOutput when the caller ignores or blocks
// SIGTTIN or its group is orphaned; a change that ignores or blocks SIGTTOU goes ahead. "/dev/tty"
// opens the caller's controlling terminal. A new descriptor
// gets the lowest free number below the soft descriptor limit.
constexpr uint64_t StandardInput = 0;
constexpr uint64_t StandardOutput = 1;
constexpr uint64_t StandardError = 2;
// A process's table starts at DefaultDescriptorLimit descriptors (its soft limit) and grows on
// demand; the hard limit starts at MaximumDescriptorLimit, which is also its ceiling.
constexpr uint64_t DefaultDescriptorLimit = 256;
constexpr uint64_t MaximumDescriptorLimit = 1024;
// RLIMIT_NOFILE's number, and the pair of limits laid out as struct rlimit.
constexpr uint64_t ResourceOpenFiles = 7;
// RLIMIT_NPROC's number, for the caller's own cap on children that are alive or not yet waited
// for. It starts at DefaultChildLimit and is not inherited; only a process with RightIdentity may
// set it above that, up to MaximumChildLimit. The limits are {cap, ceiling}: a request whose
// maximum is below its current is SyscallErrorInvalidArgument, and either above the caller's
// ceiling SyscallErrorNotPermitted; the maximum is checked and not kept.
constexpr uint64_t ResourceChildren = 6;
constexpr uint64_t DefaultChildLimit = 16;
constexpr uint64_t MaximumChildLimit = 128;
// Pages a process may have mapped (image, heap, stack, mappings) and, separately, sized in memory
// objects; SpawnRequest::page_limit chooses another for one child.
constexpr uint64_t DefaultPageLimit = 16384;
constexpr uint64_t MaximumPageLimit = 262144;
struct ResourceLimits
{
    uint64_t current;
    uint64_t maximum;
};
// MemoryMap: an anonymous mapping of length bytes (1 up to the process's page limit, rounded up to
// pages), zeroed and populated when it is made. The kernel picks the address in the mapping
// window and ignores any hint; there is no MAP_FIXED. protection is MemoryProtectRead, alone or
// with MemoryProtectWrite (SyscallErrorInvalidArgument for anything else, so never executable);
// flags are exactly MemoryMapPrivate | MemoryMapAnonymous, with descriptor -1, reserved and offset
// 0. SyscallErrorNoMemory when the page limit, the window, the frames or the process's 256
// regions run out, and then nothing is mapped. The values are Linux's.
// With flags exactly MemoryMapShared the mapping is of pages of a sized memory object: descriptor
// names it, offset (a multiple of the page size) and the length rounded up to pages must lie inside
// it (SyscallErrorInvalidArgument otherwise, also for an unsized object, for MemoryMapPrivate with
// an object and for a negative or past-the-end offset), SyscallErrorNotMappable for any other kind
// of descriptor and SyscallErrorBadDescriptor for none. protection is as for an anonymous mapping,
// so a read-only mapping is not writable and none is executable. The pages are not charged to the
// process; one call maps at most the page limit's worth. The mapping holds a reference to the
// object, which ends at MemoryUnmap or when the process's last thread has ended.
// MemoryUnmap: removes the mapped pages between address (page-aligned, in the window) and address
// + length, rounded up to pages; pages that are not mapped are skipped, and a region it cuts in
// the middle becomes two, so it can fail with SyscallErrorNoMemory when the process already has
// 256 regions.
// MemoryObjectCreate: a descriptor (Kind::Memory) for a memory object that has no frames yet.
// flags is 0 or MemoryObjectCloseOnExec (Linux's MFD_CLOEXEC); anything else is
// SyscallErrorInvalidArgument. Truncate sizes it once: length is rounded up to pages and, if
// above 0, allocates and zeroes that many frames, charged to the caller as a count of its own
// against its page limit (given back when the object is destroyed, not when the caller exits). A
// later call with the same page count succeeds, any other is SyscallErrorInvalidArgument, and 0 on
// an object that is still empty leaves it empty. SyscallErrorFileTooLarge above
// MaximumObjectPages, SyscallErrorNoMemory for the caller's limit, the system cap of half the
// frames, or frames that run out (and then nothing is allocated or charged),
// SyscallErrorInvalidArgument for a negative length or a descriptor that is no memory object.
// Reads, writes and seeks on the descriptor are SyscallErrorInvalidArgument; fstat reports a
// regular file whose size is the page count in bytes.
constexpr uint32_t MemoryObjectCloseOnExec = 1;
constexpr uint64_t MaximumObjectPages = 65536;
constexpr uint32_t MemoryProtectRead = 1;
constexpr uint32_t MemoryProtectWrite = 2;
constexpr uint32_t MemoryMapShared = 1;
constexpr uint32_t MemoryMapPrivate = 2;
constexpr uint32_t MemoryMapAnonymous = 0x20;
struct MemoryMapRequest
{
    uint64_t length;
    uint32_t protection;
    uint32_t flags;
    int32_t descriptor;
    uint32_t reserved;
    uint64_t offset;
};
static_assert(sizeof(MemoryMapRequest) == 32 && offsetof(MemoryMapRequest, length) == 0 &&
                  offsetof(MemoryMapRequest, protection) == 8 &&
                  offsetof(MemoryMapRequest, flags) == 12 &&
                  offsetof(MemoryMapRequest, descriptor) == 16 &&
                  offsetof(MemoryMapRequest, reserved) == 20 &&
                  offsetof(MemoryMapRequest, offset) == 24,
              "the kernel and the C library share MemoryMapRequest");
// DeviceControl on /dev/audio, where each open file is one playback stream of 48 kHz stereo
// signed 16-bit little-endian frames, written whole with write. GetInfo's argument is an
// AudioInfo; SetStreamVolume's and SetMaster's are a volume from 0 to AudioMaximumVolume, plus
// AudioMuted for the master; GetMaster returns the same form; Drain (argument 0) waits until the
// stream has played out.
constexpr uint64_t AudioGetInfo = 0x4100;
constexpr uint64_t AudioSetStreamVolume = 0x4101;
constexpr uint64_t AudioGetMaster = 0x4102;
constexpr uint64_t AudioSetMaster = 0x4103;
constexpr uint64_t AudioDrain = 0x4104;
constexpr uint64_t AudioMaximumVolume = 100;
constexpr uint64_t AudioMuted = 0x100;
struct AudioInfo
{
    uint32_t sample_rate;
    uint32_t channels;
    uint32_t period_frames;
    uint32_t stream_volume;
    uint32_t master_volume;
    uint32_t muted;
    uint32_t underruns;
    uint32_t total_underruns;
};
// DeviceControl on /dev/fb0, the framebuffer of the caller's virtual console. GetInfo (argument:
// a FramebufferInfo) works at any time; Acquire (argument 0) makes the open file the console's
// owner, which then draws only through Present until Release or the last close of the file;
// Present's argument points to a FramebufferPresentRequest, whose rectangle is clipped to the
// screen and whose pixels are 0x00RRGGBB.
constexpr uint64_t FramebufferGetInfo = 0x4600;
constexpr uint64_t FramebufferAcquire = 0x4601;
constexpr uint64_t FramebufferPresent = 0x4602;
constexpr uint64_t FramebufferRelease = 0x4603;
constexpr uint32_t MaximumFramebufferDimension = 16384;
// console is the caller's virtual console from 1, or 0 without one.
struct FramebufferInfo
{
    uint32_t width;
    uint32_t height;
    uint32_t console;
    uint32_t dropped_events;
};
// read on an owner's file returns whole FramebufferEvents. modifiers is the state after the event;
// Shown and Hidden have code 0 and modifiers 0. dropped_events counts the events the owner's queue
// refused since it acquired.
struct FramebufferEvent
{
    uint16_t code;
    uint8_t kind;
    uint8_t modifiers;
    uint32_t time_ms;
};
constexpr uint8_t FramebufferEventRelease = 0;
constexpr uint8_t FramebufferEventPress = 1;
constexpr uint8_t FramebufferEventRepeat = 2;
constexpr uint8_t FramebufferEventShown = 3;
constexpr uint8_t FramebufferEventHidden = 4;
constexpr uint8_t FramebufferModifierShift = 1;
constexpr uint8_t FramebufferModifierControl = 2;
constexpr uint8_t FramebufferModifierAlt = 4;
constexpr uint8_t FramebufferModifierCapsLock = 8;
constexpr uint8_t FramebufferModifierSuper = 16;
constexpr uint32_t FramebufferEventCapacity = 64;
constexpr uint64_t FramebufferAcquireRawKeys = 1;
constexpr uint64_t FramebufferAcquireKeepScreen = 2;
static_assert(sizeof(FramebufferEvent) == 8 && offsetof(FramebufferEvent, code) == 0 &&
                  offsetof(FramebufferEvent, kind) == 2 &&
                  offsetof(FramebufferEvent, modifiers) == 3 &&
                  offsetof(FramebufferEvent, time_ms) == 4,
              "the kernel and the C library share FramebufferEvent");
struct FramebufferPresentRequest
{
    uint64_t pixels;
    uint32_t stride;
    int32_t x;
    int32_t y;
    uint32_t width;
    uint32_t height;
    uint32_t flags;
};
static_assert(sizeof(FramebufferInfo) == 16 && offsetof(FramebufferInfo, width) == 0 &&
                  offsetof(FramebufferInfo, height) == 4 &&
                  offsetof(FramebufferInfo, console) == 8 &&
                  offsetof(FramebufferInfo, dropped_events) == 12,
              "the kernel and the C library share FramebufferInfo");
static_assert(sizeof(FramebufferPresentRequest) == 32 &&
                  offsetof(FramebufferPresentRequest, pixels) == 0 &&
                  offsetof(FramebufferPresentRequest, stride) == 8 &&
                  offsetof(FramebufferPresentRequest, x) == 12 &&
                  offsetof(FramebufferPresentRequest, y) == 16 &&
                  offsetof(FramebufferPresentRequest, width) == 20 &&
                  offsetof(FramebufferPresentRequest, height) == 24 &&
                  offsetof(FramebufferPresentRequest, flags) == 28,
              "the kernel and the C library share FramebufferPresentRequest");
// Display modes. GetModes (argument: a FramebufferModes) works at any time; SetMode (argument: a
// FramebufferMode) only for the console's owner, and changes the size of every console's screen.
// The owner then reads a Resized event (code 0): GetInfo gives the new size, and the pixels it
// presented before are gone.
constexpr uint64_t FramebufferGetModes = 0x4604;
constexpr uint64_t FramebufferSetMode = 0x4605;
constexpr uint8_t FramebufferEventResized = 5;
constexpr uint32_t MaximumFramebufferModes = 16;
struct FramebufferMode
{
    uint32_t width;
    uint32_t height;
};
// changeable is 0 when the display keeps its size; modes then lists the current size only.
struct FramebufferModes
{
    uint32_t count;
    uint32_t changeable;
    FramebufferMode modes[MaximumFramebufferModes];
};
static_assert(sizeof(FramebufferMode) == 8 && sizeof(FramebufferModes) == 8 + 8 * 16 &&
                  offsetof(FramebufferModes, modes) == 8,
              "the kernel and the C library share FramebufferModes");
// Duplicate flags: replace exactly the target descriptor, as dup2 does, rather than taking the
// lowest free one at or above it; and mark the new descriptor close-on-exec.
constexpr uint64_t DuplicateExact = 1U << 0;
constexpr uint64_t DuplicateCloseOnExec = 1U << 1;
// Pipe flags: both new descriptors are close-on-exec, and both ends are OpenNonBlocking.
constexpr uint64_t PipeCloseOnExec = 1U << 0;
constexpr uint64_t PipeNonBlocking = 1U << 1;
// DescriptorFlags bits.
constexpr uint64_t DescriptorCloseOnExec = 1U << 0;

// Socket families, types and protocols, with Linux's numbers. Stream sockets are TCP. Datagram
// sockets are UDP, the default protocol 0, or ICMP. ICMP datagram sockets send echo requests and
// receive the replies, like Linux's unprivileged ping sockets: the kernel sets each request's
// identifier to the socket's port and computes its checksum.
constexpr uint64_t SocketFamilyLocal = 1;
constexpr uint64_t SocketFamilyIpv4 = 2;
constexpr uint64_t SocketFamilyIpv6 = 10;
constexpr uint64_t SocketStream = 1;
constexpr uint64_t SocketDatagram = 2;
// Socket type flags, which Accept's flags take too: the descriptor is close-on-exec, and its open
// file OpenNonBlocking. A non-blocking TCP Connect fails with SyscallErrorInProgress once the
// handshake has started; the socket polls writable when it ends, and SocketOptionError tells how.
constexpr uint64_t SocketCloseOnExec = 1U << 19;
constexpr uint64_t SocketNonBlocking = 1U << 11;
constexpr uint64_t SocketProtocolIcmp = 1;
constexpr uint64_t SocketProtocolTcp = 6;
constexpr uint64_t SocketProtocolUdp = 17;
constexpr uint64_t SocketProtocolIcmpv6 = 58;
// Socket options. A receive timeout in milliseconds, after which ReceiveFrom fails with
// SyscallErrorWouldBlock; 0 waits forever. The error, which GetSocketOption only reads: a failed
// TCP connection's, or a UDP socket's from an ICMP message, which reading it clears; 0 for none.
constexpr uint64_t SocketOptionReceiveTimeout = 1;
constexpr uint64_t SocketOptionError = 2;
// Local sockets only, read only: the ID of the process that made the peer (the one that called
// SocketPair or Connect for a server-side connection, the listener's Listen for a client).
constexpr uint64_t SocketOptionPeerProcess = 3;
// Local sockets only, read only: a PeerCredentials, copied from the process that made the peer when
// it called Connect, Listen or SocketPair (docs/design/security.md 5.7).
constexpr uint64_t SocketOptionPeerCredentials = 4;
// SendTo flag, Linux's MSG_NOSIGNAL: a broken connection fails without raising SIGPIPE.
constexpr uint64_t SocketMessageNoSignal = 0x4000;
// SendTo and ReceiveFrom flag, Linux's MSG_DONTWAIT: this call is non-blocking.
constexpr uint64_t SocketMessageDontWait = 0x40;
// ReceiveMessage result_flags (Linux's MSG_CTRUNC): descriptors came with the bytes that the
// array had no room for, or that the table could not take; they were closed.
constexpr uint32_t SocketMessageControlTruncated = 8;
// ReceiveMessage flag (Linux's MSG_CMSG_CLOEXEC): the installed descriptors are close-on-exec.
constexpr uint64_t SocketMessageCloseOnExec = 0x40000000;
// Listen keeps at most this many connections waiting for Accept; a larger backlog is cut down.
constexpr uint64_t MaximumListenBacklog = 16;
// ShutdownSocket's how: stop receiving, stop sending (TCP sends FIN), or both.
constexpr uint64_t SocketShutdownRead = 0;
constexpr uint64_t SocketShutdownWrite = 1;
constexpr uint64_t SocketShutdownBoth = 2;

// Poll takes an array of these, laid out as struct pollfd, and fills in returned_events. A
// negative descriptor is skipped; one that is not open reports PollInvalid. PollError, PollHangUp
// and PollInvalid are reported whether asked for or not. At most the soft descriptor limit of
// entries; more fail with SyscallErrorInvalidArgument.
struct PollDescriptor
{
    int32_t descriptor;
    int16_t events;
    int16_t returned_events;
};

// One record of /dev/mouse, the layout of Linux's struct input_event on 64-bit targets. The time is
// the monotonic uptime. Types and codes are Linux's (<featheros/input.h>).
struct InputEvent
{
    int64_t seconds;
    int64_t microseconds;
    uint16_t type;
    uint16_t code;
    int32_t value;
};

static_assert(sizeof(InputEvent) == 24 && offsetof(InputEvent, microseconds) == 8 &&
                  offsetof(InputEvent, type) == 16 && offsetof(InputEvent, code) == 18 &&
                  offsetof(InputEvent, value) == 20,
              "the kernel and the C library share InputEvent");

constexpr uint16_t InputEventSync = 0;
constexpr uint16_t InputEventKey = 1;
constexpr uint16_t InputEventRelative = 2;
constexpr uint16_t InputEventAbsolute = 3;
constexpr uint16_t InputSyncReport = 0;
constexpr uint16_t InputSyncDropped = 3;
constexpr uint16_t InputRelativeX = 0;
constexpr uint16_t InputRelativeY = 1;
constexpr uint16_t InputRelativeHorizontalWheel = 6;
constexpr uint16_t InputRelativeWheel = 8;
constexpr uint16_t InputAbsoluteX = 0;
constexpr uint16_t InputAbsoluteY = 1;
constexpr uint16_t InputButtonLeft = 0x110;

constexpr int16_t PollReadable = 0x1;
constexpr int16_t PollWritable = 0x4;
constexpr int16_t PollError = 0x8;
constexpr int16_t PollHangUp = 0x10;
constexpr int16_t PollInvalid = 0x20;
// Poll's milliseconds: wait until a descriptor has events.
constexpr uint64_t PollForever = UINT64_MAX;

// An address of either IP version, which fills the first 4 or all 16 bytes of address, in network
// order. The port is in host order.
struct SocketAddress
{
    uint16_t family;
    uint16_t port;
    uint32_t scope;
    uint8_t address[16];
};

// The network interface's settings, which NetworkSettings stores in old_settings before applying
// the parts of new_settings that changes names. IPv4 is set by DHCP or by hand, and is 0.0.0.0
// until then; IPv6 comes from router advertisements and cannot be changed. The name servers set
// with NetworkChangeNameServers come first, then one a router advertised; port 0 means 53.
// NetworkChangeLink takes the link down, which resets the device and drops every address and
// connection off the machine, or brings it back up; IPv4 cannot be set while it is down.
constexpr uint64_t NetworkChangeIpv4 = 1U << 0;
constexpr uint64_t NetworkChangeNameServers = 1U << 1;
constexpr uint64_t NetworkChangeLink = 1U << 2;
constexpr uint64_t MaximumNameServers = 3;

struct NetworkSettings
{
    uint8_t mac[6];
    uint8_t ipv4_prefix_length;
    uint8_t ipv6_prefix_length;
    uint8_t ipv4_address[4];
    uint8_t ipv4_gateway[4];
    // All zero when missing.
    uint8_t ipv6_link_local[16];
    uint8_t ipv6_global[16];
    uint8_t ipv6_router[16];
    // 1 while the link is up, else 0.
    uint32_t link_up;
    uint32_t name_server_count;
    SocketAddress name_servers[MaximumNameServers];
};

// Local (AF_UNIX) stream sockets, whose names are abstract: name[0] must be 0, and the name is
// the first `length` bytes, 1 to MaximumLocalNameLength, embedded zero bytes included. Bind,
// Connect, Accept and SocketName take the family first and then the rest of the address by family;
// a local socket's address is this struct, and the others' a SocketAddress. SocketName and Accept
// store length 0 for a socket that has no name. A name that does not start with 0 (a file path),
// an empty one or one over the maximum is SyscallErrorInvalidArgument.
constexpr uint32_t MaximumLocalNameLength = 107;
constexpr uint32_t LocalSocketBufferSize = 65536;
constexpr uint32_t MaximumPassedDescriptors = 8;
// Descriptors sent over local sockets and not yet received or dropped, in the whole system.
constexpr uint32_t MaximumInFlightDescriptors = 4096;
struct LocalSocketAddress
{
    uint16_t family;
    uint16_t length;
    char name[108];
};
static_assert(sizeof(LocalSocketAddress) == 112 && offsetof(LocalSocketAddress, family) == 0 &&
                  offsetof(LocalSocketAddress, length) == 2 &&
                  offsetof(LocalSocketAddress, name) == 4,
              "the kernel and the C library share LocalSocketAddress");
static_assert(offsetof(SocketAddress, family) == 0, "both addresses start with the family");

// For SendMessage and ReceiveMessage: one buffer, and for a local socket up to
// MaximumPassedDescriptors descriptors (an array of int32_t) that travel with the buffer's first
// byte, as SCM_RIGHTS does. Sending, descriptor_count says how many descriptors the array holds
// (more than the maximum, or any with length 0, is SyscallErrorInvalidArgument; any on an IP socket
// too). Receiving, it is the array's capacity (cut to the maximum; 0 or no array means no room) and
// is set to the number stored, and result_flags to SocketMessageControlTruncated if descriptors
// were closed unreceived. The kernel copies the header in once and stores only the last two fields.
struct SocketMessageHeader
{
    uint64_t buffer;
    uint64_t length;
    uint64_t descriptors;
    uint32_t descriptor_count;
    uint32_t result_flags;
};
static_assert(sizeof(SocketMessageHeader) == 32 && offsetof(SocketMessageHeader, buffer) == 0 &&
                  offsetof(SocketMessageHeader, length) == 8 &&
                  offsetof(SocketMessageHeader, descriptors) == 16 &&
                  offsetof(SocketMessageHeader, descriptor_count) == 24 &&
                  offsetof(SocketMessageHeader, result_flags) == 28,
              "the kernel and the C library share SocketMessageHeader");

// For SendTo and ReceiveFrom; address points to a SocketAddress. SendTo needs one, and ReceiveFrom
// stores the sender there unless it is 0.
struct SocketMessage
{
    uint64_t buffer;
    uint64_t length;
    uint64_t address;
};

// A mode's type bits, with Linux's values, as st_mode holds them; the low 12 bits are the
// permissions (07777). A directory entry's type is the same bits shifted down, as d_type.
constexpr uint32_t ModeTypeMask = 0170000;
constexpr uint32_t ModeFifo = 0010000;
constexpr uint32_t ModeCharacterDevice = 0020000;
constexpr uint32_t ModeDirectory = 0040000;
constexpr uint32_t ModeBlockDevice = 0060000;
constexpr uint32_t ModeRegular = 0100000;
constexpr uint32_t ModeSymbolicLink = 0120000;
constexpr uint32_t ModeSocket = 0140000;
constexpr uint32_t ModePermissionMask = 07777;
constexpr uint32_t EntryTypeShift = 12;

// ReadDirectory's entry. The node is the one Stat reports for the file, or 0 when the
// filesystem cannot tell; size is 0 for directories.
struct DirectoryEntry
{
    uint64_t node;
    uint64_t size;
    // The mode's type bits shifted down by EntryTypeShift (DT_DIR and the rest); 0 if unknown.
    uint32_t type;
    uint32_t reserved;
    char name[MaximumNameLength + 1];
};

static_assert(sizeof(DirectoryEntry) == 280 && offsetof(DirectoryEntry, size) == 8 &&
                  offsetof(DirectoryEntry, type) == 16 && offsetof(DirectoryEntry, name) == 24,
              "the kernel and the C library share DirectoryEntry's layout");

// What one ReadDirectoryEntries call gives at most; a larger capacity counts as this.
constexpr uint64_t MaximumDirectoryBatch = 64;

// ReadDirectoryEntries' request.
struct DirectoryRead
{
    // 0 at the start and opaque afterwards; advanced past the entries the call returns, and left
    // alone by a call that fails.
    uint64_t cursor;
    // The address of capacity DirectoryEntry; a capacity of 0 is an invalid argument.
    uint64_t entries;
    uint64_t capacity;
};

static_assert(sizeof(DirectoryRead) == 24 && offsetof(DirectoryRead, cursor) == 0,
              "the kernel and the C library share DirectoryRead's layout");

enum class FileType : uint32_t
{
    // A zeroed FileStatus; the kernel never reports it.
    Unknown = 0,
    Regular = 1,
    Directory = 2,
    Terminal = 3,
    // Under /dev, a pseudo-terminal's master, or an ext2 device node.
    Device = 4,
    Pipe = 5,
    Socket = 6,
    SymbolicLink = 7,
};

// Since 1970-01-01 UTC.
struct FileTime
{
    int64_t seconds;
    uint32_t nanoseconds;
    uint32_t reserved;
};

// FileTime::nanoseconds of SetFileTimes' request: the time is now, or stays as it is.
constexpr uint32_t TimeNow = 0x3fffffff;
constexpr uint32_t TimeOmit = 0x3ffffffe;
// New access and modification times; a null pointer is both TimeNow.
struct FileTimeChange
{
    FileTime access_time;
    FileTime modify_time;
};
static_assert(sizeof(FileTimeChange) == 32);

// Stat's and StatDescriptor's result, which the C library turns into struct stat. Every mount
// has a device number of its own, and node numbers are unique within it; pipes, sockets and
// terminals have device 0 and a node number of their own. Filesystems without owners or times,
// such as FAT16 and the virtual ones, report 0 for them.
struct FileStatus
{
    uint64_t device;
    uint64_t node;
    // Type and permission bits; permissions are stored, not enforced.
    uint32_t mode;
    uint32_t link_count;
    uint32_t owner;
    uint32_t group;
    uint64_t size;
    FileTime access_time;
    FileTime modify_time;
    FileTime change_time;
    // The kind of open file, which tells terminals apart from the other character devices.
    FileType type;
    // Nothing can be written there: /system, /proc, a read-only mount, or a pipe's read end.
    bool read_only;
};

static_assert(sizeof(FileTime) == 16 && sizeof(FileStatus) == 96 &&
                  offsetof(FileStatus, node) == 8 && offsetof(FileStatus, mode) == 16 &&
                  offsetof(FileStatus, link_count) == 20 && offsetof(FileStatus, owner) == 24 &&
                  offsetof(FileStatus, group) == 28 && offsetof(FileStatus, size) == 32 &&
                  offsetof(FileStatus, access_time) == 40 &&
                  offsetof(FileStatus, modify_time) == 56 &&
                  offsetof(FileStatus, change_time) == 72 && offsetof(FileStatus, type) == 88 &&
                  offsetof(FileStatus, read_only) == 92,
              "the kernel and the C library share FileStatus's layout");

// The longest disk name Eject takes, a "/dev/" prefix and the terminator included.
constexpr size_t MaximumDiskNameLength = 32;

// Results at or above SyscallErrorBase report failures instead of values. As on Linux, the top
// 4095 values are reserved, which no size, address, or process ID ever reaches.
constexpr uint64_t SyscallErrorBase = UINT64_MAX - 4094;
constexpr uint64_t SyscallErrorFailed = UINT64_MAX;
constexpr uint64_t SyscallErrorNotFound = UINT64_MAX - 1;
constexpr uint64_t SyscallErrorInvalidArgument = UINT64_MAX - 2;
constexpr uint64_t SyscallErrorNotForeground = UINT64_MAX - 3;
constexpr uint64_t SyscallErrorInterrupted = UINT64_MAX - 4;
constexpr uint64_t SyscallErrorTooManyOpenFiles = UINT64_MAX - 5;
// A disk file has either one writer or any number of readers, and an open file cannot be removed.
constexpr uint64_t SyscallErrorBusy = UINT64_MAX - 6;
constexpr uint64_t SyscallErrorWouldBlock = UINT64_MAX - 7;
constexpr uint64_t SyscallErrorNotPermitted = UINT64_MAX - 8;
// The descriptor is not open, or not open for that kind of access.
constexpr uint64_t SyscallErrorBadDescriptor = UINT64_MAX - 9;
// A pointer argument is not mapped, or not writable where the kernel must write.
constexpr uint64_t SyscallErrorBadAddress = UINT64_MAX - 10;
constexpr uint64_t SyscallErrorReadOnly = UINT64_MAX - 11;
constexpr uint64_t SyscallErrorExists = UINT64_MAX - 12;
constexpr uint64_t SyscallErrorNotDirectory = UINT64_MAX - 13;
constexpr uint64_t SyscallErrorNotEmpty = UINT64_MAX - 14;
// Terminals and pipes cannot seek.
constexpr uint64_t SyscallErrorNotSeekable = UINT64_MAX - 15;
constexpr uint64_t SyscallErrorNameTooLong = UINT64_MAX - 16;
constexpr uint64_t SyscallErrorIsDirectory = UINT64_MAX - 17;
// Wait names a process that is not the caller's child.
constexpr uint64_t SyscallErrorNotChild = UINT64_MAX - 18;
constexpr uint64_t SyscallErrorNoMemory = UINT64_MAX - 19;
constexpr uint64_t SyscallErrorNotExecutable = UINT64_MAX - 20;
// The result does not fit the caller's buffer.
constexpr uint64_t SyscallErrorRange = UINT64_MAX - 21;
// A write to a pipe that nobody can read any more.
constexpr uint64_t SyscallErrorBrokenPipe = UINT64_MAX - 22;
// A wait with a time limit reached it first.
constexpr uint64_t SyscallErrorTimedOut = UINT64_MAX - 23;
// A rename between two filesystems, such as the disk and /tmp.
constexpr uint64_t SyscallErrorCrossDevice = UINT64_MAX - 24;
// Socket calls on another kind of descriptor.
constexpr uint64_t SyscallErrorNotSocket = UINT64_MAX - 25;
constexpr uint64_t SyscallErrorFamilyNotSupported = UINT64_MAX - 26;
// A socket type and protocol the kernel does not provide.
constexpr uint64_t SyscallErrorProtocolNotSupported = UINT64_MAX - 27;
constexpr uint64_t SyscallErrorMessageTooLong = UINT64_MAX - 28;
constexpr uint64_t SyscallErrorAddressInUse = UINT64_MAX - 29;
// Binding to an address that is not the machine's own.
constexpr uint64_t SyscallErrorAddressNotAvailable = UINT64_MAX - 30;
constexpr uint64_t SyscallErrorNetworkUnreachable = UINT64_MAX - 31;
// The destination, or the gateway toward it, did not answer address resolution.
constexpr uint64_t SyscallErrorHostUnreachable = UINT64_MAX - 32;
constexpr uint64_t SyscallErrorNoBuffers = UINT64_MAX - 33;
constexpr uint64_t SyscallErrorDestinationRequired = UINT64_MAX - 34;
constexpr uint64_t SyscallErrorOptionNotSupported = UINT64_MAX - 35;
constexpr uint64_t SyscallErrorConnectionRefused = UINT64_MAX - 36;
constexpr uint64_t SyscallErrorConnectionReset = UINT64_MAX - 37;
constexpr uint64_t SyscallErrorNotConnected = UINT64_MAX - 38;
constexpr uint64_t SyscallErrorAlreadyConnected = UINT64_MAX - 39;
// Such as Listen on a datagram socket.
constexpr uint64_t SyscallErrorOperationNotSupported = UINT64_MAX - 40;
// A second Connect while the first is still opening the connection.
constexpr uint64_t SyscallErrorAlreadyInProgress = UINT64_MAX - 41;
// A non-blocking Connect that goes on in the background.
constexpr uint64_t SyscallErrorInProgress = UINT64_MAX - 42;
// The network link is down, so only loopback addresses can be reached.
constexpr uint64_t SyscallErrorNetworkDown = UINT64_MAX - 43;
// Terminal calls on another kind of descriptor, or tcsetpgrp on a terminal that is not the
// caller's controlling terminal.
constexpr uint64_t SyscallErrorNotTerminal = UINT64_MAX - 44;
// Opening "/dev/tty" without a controlling terminal.
constexpr uint64_t SyscallErrorNoDevice = UINT64_MAX - 45;
// Opening a pseudo-terminal's slave while it is locked or its master is closed.
constexpr uint64_t SyscallErrorInputOutput = UINT64_MAX - 46;
// Mounting a filesystem type the kernel does not have.
constexpr uint64_t SyscallErrorUnknownFilesystemType = UINT64_MAX - 47;
// More than MaximumSymbolicLinks links on the way, or OpenNoFollow on a link.
constexpr uint64_t SyscallErrorLoop = UINT64_MAX - 48;
constexpr uint64_t SyscallErrorNoSpace = UINT64_MAX - 49;
// A file, or a directory's subdirectories, past the filesystem's link limit.
constexpr uint64_t SyscallErrorTooManyLinks = UINT64_MAX - 50;
constexpr uint64_t SyscallErrorFileTooLarge = UINT64_MAX - 51;
// More disk files open in the system than the kernel tracks (as ENFILE); a process at its own
// descriptor limit gets SyscallErrorTooManyOpenFiles.
constexpr uint64_t SyscallErrorTooManyFilesInSystem = UINT64_MAX - 52;
// MemoryMap with MemoryMapShared on a descriptor that is not a memory object (ENODEV).
constexpr uint64_t SyscallErrorNotMappable = UINT64_MAX - 53;
// SendMessage with descriptors while MaximumInFlightDescriptors are already queued in the system
// (as Linux's ETOOMANYREFS).
constexpr uint64_t SyscallErrorTooManyReferences = UINT64_MAX - 54;
// Spawn once a shutdown has begun (as Linux's ESHUTDOWN): no process starts again before the
// machine stops.
constexpr uint64_t SyscallErrorShuttingDown = UINT64_MAX - 55;
// A mode or an ownership rule refuses the caller (as Linux's EACCES); SyscallErrorNotPermitted is
// for a missing right.
constexpr uint64_t SyscallErrorAccessDenied = UINT64_MAX - 56;

constexpr bool IsSyscallError(uint64_t value)
{
    return value >= SyscallErrorBase;
}

// Signals, with Linux's numbers.
constexpr int SignalCount = 32;
constexpr int SignalHangUp = 1;
constexpr int SignalInterrupt = 2;
constexpr int SignalQuit = 3;
constexpr int SignalTrap = 5;
constexpr int SignalAbort = 6;
constexpr int SignalKill = 9;
constexpr int SignalUser1 = 10;
constexpr int SignalSegmentationFault = 11;
constexpr int SignalUser2 = 12;
constexpr int SignalPipe = 13;
constexpr int SignalAlarm = 14;
constexpr int SignalTerminate = 15;
constexpr int SignalChild = 17;
constexpr int SignalContinue = 18;
// SignalStop cannot be handled, blocked or ignored. Every stop signal's default action stops the
// process until SignalContinue; a stopped process still ends on SignalKill.
constexpr int SignalStop = 19;
constexpr int SignalTerminalStop = 20;
constexpr int SignalTerminalInput = 21;
constexpr int SignalTerminalOutput = 22;
constexpr int SignalWindowChange = 28;

// handler is SignalDefault, SignalIgnore, or the address of a function taking the signal number.
// It returns to restorer, which must make the SignalReturn syscall; the C library supplies one.
// mask lists further signals to block while the handler runs.
struct SignalAction
{
    uint64_t handler;
    uint64_t mask;
    uint64_t flags;
    uint64_t restorer;
};

constexpr uint64_t SignalDefault = 0;
constexpr uint64_t SignalIgnore = 1;
// SignalAction flags: go back to the default action once the handler starts, and do not block
// the signal itself while its handler runs.
constexpr uint64_t SignalResetHandler = 1U << 0;
constexpr uint64_t SignalNoDefer = 1U << 1;
// SignalMask operations.
constexpr uint64_t SignalMaskBlock = 0;
constexpr uint64_t SignalMaskUnblock = 1;
constexpr uint64_t SignalMaskSet = 2;

// A terminal's input settings. Canonical reads return one edited line at a time; otherwise a
// read returns once `minimum` bytes arrived, and `timeout`, in tenths of a second, limits the wait
// for the first byte (minimum 0) or between bytes. With TerminalSignals, Ctrl+C sends SIGINT
// instead of arriving as byte 3. On a controlling terminal only the foreground group may change
// them, and the process that did keeps them until it changes them back or exits, which restores
// the defaults.
struct TerminalSettings
{
    uint32_t flags;
    uint8_t minimum;
    uint8_t timeout;
    uint16_t reserved;
};

constexpr uint32_t TerminalCanonical = 1U << 0;
constexpr uint32_t TerminalEcho = 1U << 1;
constexpr uint32_t TerminalSignals = 1U << 2;
// Reads deliver Enter's '\r' as '\n'.
constexpr uint32_t TerminalCarriageReturnToNewline = 1U << 3;
// A read waiting for its first byte returns none once other output reached the screen and paused,
// with the cursor at the start of a row, so a line editor can draw its line again below it.
constexpr uint32_t TerminalWakeOnOutput = 1U << 4;
constexpr uint32_t TerminalDefaultFlags =
    TerminalCanonical | TerminalEcho | TerminalSignals | TerminalCarriageReturnToNewline;
constexpr uint32_t TerminalFlags = TerminalDefaultFlags | TerminalWakeOnOutput;

// Pseudo-terminals: opening "/dev/ptmx" creates a pair and returns its master, whose slave is
// "/dev/pts/N", at most MaximumPseudoTerminals pairs. Bytes written to the master are the slave's
// input, as if typed; what programs write to the slave is read from the master. The slave starts
// locked, and opening it fails with SyscallErrorInputOutput until TerminalControlUnlock, or once
// the master is closed. TerminalControl requests on a master, SyscallErrorNotTerminal on anything
// else: the pair's number, and locking the slave (argument 1) or unlocking it (argument 0).
// TerminalControlSetSize also works on any terminal: its argument holds the rows in bits 32-63 and
// the columns in bits 0-31, each at most MaximumTerminalDimension, and a change sends
// SignalWindowChange to the foreground group.
// TerminalControlHoldSwitch (argument 1 or 0, the descriptor is ignored) is for a real uid 0 with
// RightSeat whose controlling terminal is a text console: while it lives and holds it, no console
// whose terminal has another session than its own can be shown, and taking it shows its console.
// SyscallErrorBusy for a second holder, SyscallErrorNotPermitted without the right or for a
// release by another process, SyscallErrorNotTerminal without a console.
// TerminalControlFlush (argument 0) drops the input a terminal has not given out yet, with the
// access a read has: SyscallErrorInputOutput for a caller outside the session or a stale
// descriptor, SIGTTIN for a background group, SyscallErrorNotTerminal for other descriptors.
constexpr uint32_t MaximumPseudoTerminals = 16;
constexpr uint64_t TerminalControlNumber = 0;
constexpr uint64_t TerminalControlLock = 1;
constexpr uint64_t TerminalControlSetSize = 2;
constexpr uint64_t TerminalControlHoldSwitch = 3;
constexpr uint64_t TerminalControlFlush = 4;
constexpr uint32_t MaximumTerminalDimension = 0xFFFF;

// Exit statuses the kernel reports for programs it terminated: after a CPU exception, or because
// of signal n, as ExitStatusSignalBase + n.
constexpr uint64_t ExitStatusFault = UINT64_MAX;
constexpr uint64_t ExitStatusKernelAccessFault = UINT64_MAX - 1;
constexpr uint64_t ExitStatusSignalBase = UINT64_MAX - 0x100;

constexpr bool IsSignalExit(uint64_t status)
{
    return status > ExitStatusSignalBase && status < ExitStatusSignalBase + SignalCount;
}

} // namespace FeatherOS::User

#endif
