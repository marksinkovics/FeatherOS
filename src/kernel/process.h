#ifndef FEATHEROS_PROCESS_H
#define FEATHEROS_PROCESS_H

#include "kernel/accounts.h"
#include "kernel/elf/elf_loader.h"
#include "kernel/memory/page_allocator.h"
#include "kernel/memory/regions.h"
#include "kernel/memory/virtual_memory.h"
#include "kernel/security/spawn_request.h"
#include "kernel/signals.h"
#include "kernel/sync/spinlock.h"
#include "kernel/user_context.h"
#include "user/process.h"

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::Process
{

using ProcessId = uint64_t;

#if defined(ARCH_x86_64)
constexpr uint64_t UserStackAddress = 0x10000000;
constexpr uint64_t UserAddressLimit = 0x0000800000000000;
constexpr uint64_t RandomStackWindowBase = 0x0000700000000000;
constexpr uint64_t DefaultImageBase = 0x400000;
#elif defined(ARCH_aarch64)
constexpr uint64_t UserStackAddress = 0x0000400010000000;
// The page-table code treats addresses with bit 47 set as kernel-half, as on x86-64.
constexpr uint64_t UserAddressLimit = 0x0000800000000000;
constexpr uint64_t RandomStackWindowBase = 0x0000600000000000;
constexpr uint64_t DefaultImageBase = 0x0000400000000000;
#else
#error "Unsupported architecture for user processes"
#endif
static_assert(Signals::HandlerAddressLimit == UserAddressLimit);
constexpr uint64_t UserStackTop = UserStackAddress + 4096;
// The stack grows down on demand through this region; its lowest page always stays unmapped.
constexpr uint64_t UserStackRegionPages = User::StackRegionPages;
constexpr uint64_t UserStackPages = UserStackRegionPages * User::MaximumThreads;
// The default layout keeps this much room for the image and heap below every thread's stack.
constexpr uint64_t DefaultImageRoom = 64ULL << 20;
static_assert(UserStackTop - UserStackPages * Memory::PageSize >=
              DefaultImageBase + DefaultImageRoom);
// Every program sees its read-only ProgramArguments block here, one guard page above its stack,
// in ArgumentsPages pages.
constexpr uint64_t ArgumentsAddress = UserStackAddress + 2 * 4096;
constexpr uint64_t RandomStackWindowPages = 1ULL << 28;
static_assert(RandomStackWindowBase + RandomStackWindowPages * Memory::PageSize <=
              UserAddressLimit);
constexpr uint64_t ArgumentsPages = User::ProgramArgumentsPages;
static_assert(UserStackPages + 1 + ArgumentsPages < RandomStackWindowPages);
constexpr uint64_t RandomHeapOffsetPages = 1ULL << 16;
// Position-independent images load at a random page in this window, far below the stack window.
constexpr uint64_t RandomImageWindowBase = 0x0000100000000000;
constexpr uint64_t RandomImageWindowPages = 1ULL << 28;

// Mappings live in their own window, above the image window and below the stack windows. A
// random layout starts a process's first mapping at a random page below MapRandomPages.
constexpr uint64_t MapWindowBase = 0x0000200000000000;
constexpr uint64_t MapWindowSize = 1ULL << 37;
constexpr uint64_t MapRandomPages = 1ULL << 24;
static_assert(MapRandomPages * Memory::PageSize < MapWindowSize);
static_assert(RandomImageWindowBase + RandomImageWindowPages * Memory::PageSize <= MapWindowBase);
static_assert(MapWindowBase + MapWindowSize <= RandomStackWindowBase);
static_assert(DefaultImageBase + (1ULL << 32) <= MapWindowBase ||
              MapWindowBase + MapWindowSize <= DefaultImageBase);

struct UserLayout
{
    uint64_t image_base;
    uint64_t stack_top;
    uint64_t arguments_address;
    uint64_t heap_offset;
    uint64_t map_base;
};

UserLayout DefaultUserLayout();
UserLayout RandomUserLayout();

struct LazyImage;

// An ELF image loaded into its own address space, ready to run as a scheduler task. Its threads
// share it; execution_context is the main thread's.
struct UserProgram
{
    Memory::AddressSpace address_space;
    // Threads on different CPUs map pages at once: it guards the mappings and the page count.
    mutable Sync::SpinLock memory_lock;
    uint32_t mapped_page_count GUARDED_BY(memory_lock);
    // The most mapped_page_count has been, for sizing page limits (/proc/<pid>/status).
    uint32_t peak_page_count GUARDED_BY(memory_lock);
    // Frames of the memory objects this process sized, which count against page_limit on their
    // own (Memory::ObjectOwnerHooks).
    uint32_t object_pages GUARDED_BY(memory_lock);
    // What the account was charged for the regions' page tables, which no page count includes.
    uint32_t table_pages GUARDED_BY(memory_lock);
    // Who pays for this process's pages: the real user it started with, for its whole life.
    Accounts::Payer payer;
    uint32_t page_limit;
    // Bit n is set while thread stack slot n holds a thread's stack, from its creation until it
    // is joined and its pages are gone from every CPU (Memory::ReleaseThreadStack); slot 0 is the
    // main thread's.
    uint32_t stack_slots GUARDED_BY(memory_lock);
    // The PT_TLS template in the program's memory; each thread's TLS block starts as a copy.
    uint64_t tls_template;
    uint64_t tls_file_size;
    uint64_t tls_memory_size;
    uint64_t tls_alignment;
    uint64_t entry_point;
    uint64_t stack_pointer;
    uint64_t argument_pointer;
    uint64_t heap_start;
    uint64_t heap_break;
    // The image's pages and the union of its segments' permissions, for /proc/<pid>/maps.
    uint64_t image_start;
    uint64_t image_end;
    bool image_writable;
    bool image_executable;
    // The mappings in the window starting at layout.map_base.
    Memory::RegionList regions GUARDED_BY(memory_lock);
    // Holds of memory_lock that cleared window entries whose shootdown and frame release are not
    // finished (see user_mappings.h).
    uint32_t unflushed_unmaps GUARDED_BY(memory_lock);
    // The read-only segments left unmapped at load, filled by page faults; null when every
    // segment was loaded. Set before the load and freed with the program.
    LazyImage* lazy;
    UserLayout layout;
    UserExecutionContext execution_context;
};

enum class SpawnStatus : uint8_t
{
    Started,
    NotFound,
    IsDirectory,
    NameTooLong,
    InvalidExecutable,
    InvalidArguments,
    NoResources,
    // The program file is open for writing.
    Busy,
    // Too many symbolic links on the way to the program.
    Loop,
    // StopOtherProcesses has begun: nothing starts again.
    ShuttingDown,
    // The caller already has as many children as its cap allows (SyscallErrorWouldBlock, EAGAIN),
    // which is not NoResources: no memory.
    TooManyChildren,
    // SpawnOptions::error says why: a rule of SpawnWith refused the child.
    Refused,
    // The program has no execute bit for the caller, or lies on a noexec mount (EACCES).
    AccessDenied,
};

// What SpawnWith adds to a Spawn.
struct SpawnOptions
{
    // The parsed request: the child's rights and identity come from Security::Derive, never from
    // the caller's own object; its flags are the Spawn flags.
    Security::SpawnWithRequest request;
    // With request.set_directory: the path the child starts in, joined to the caller's working
    // directory. A path, not a reference: the directory can go before the child runs, as for a
    // chdir that is followed by an rmdir.
    const char* directory = nullptr;
    // Set with SpawnStatus::Refused.
    uint64_t error = 0;
};

void Initialize(uint64_t hhdm_offset);

void InitializeUserProgram(UserProgram* program);
// Creates an address space for image with its segments, read from source, a stack, and a copy
// of arguments. Leaves the caller's address space active. On failure, the caller destroys
// program->address_space if its root is set.
bool LoadUserProgram(const ELF::Image& image, const ELF::Source& source,
                     const User::ProgramArguments& arguments, UserProgram* program);
// Maps a stack page for a not-present user fault in the growable stack region.
bool HandleUserPageFault(UserExecutionContext* context, uint64_t fault_address);
// Records the user program counter an interrupt found in /proc/perf's profile and, for the process
// ProfileStart named, a frame-pointer backtrace into the profile ring.
void SampleUser(UserExecutionContext* context, uint64_t pc, uint64_t frame_pointer);
// Where the program's image is loaded (0 without a program), for crash reports.
uint64_t UserImageBase(const UserExecutionContext* context);
// The process id and command name of the program the context runs; false without a process.
bool DescribeUserProcess(const UserExecutionContext* context, uint64_t* process_id, char* name,
                         size_t capacity);
// For signal frames: copy between kernel memory and the current program's memory, mapping
// stack pages on demand. False for memory the program cannot write or read.
bool CopyToCurrentUser(UserExecutionContext* context, uint64_t address, const void* source,
                       size_t size);
bool CopyFromCurrentUser(UserExecutionContext* context, uint64_t address, void* destination,
                         size_t size);
// The calling thread's next signal, on its way to user mode. For a Stop decision the process has
// stopped, unless a terminal stop signal reached an orphaned group; taking the signal and
// stopping happen under the lock SIGCONT takes, so a SIGCONT sent meanwhile is not lost.
Signals::Decision TakeSignal(UserExecutionContext* context);
// Before a thread returns to user mode: waits while its process is stopped, until SIGCONT or
// SIGKILL. True if the thread waited, which may have run other tasks on this CPU.
bool HoldWhileStopped(UserExecutionContext* context, void* frame);
// A breakpoint or single-step trap from user mode: if the process is traced, stops it (the
// caller then holds in HoldWhileStopped) and returns true; false means the trap is a fault.
bool TraceTrap(UserExecutionContext* context);
// Scheduler task entry: runs a loaded program in user mode and returns its exit status.
uint64_t RunUserProgram(void* program);

// Starts the program that command_line's first word names: a file in /system for a name without a
// '/', otherwise a path relative to the parent's working directory.
// environment is a kernel copy of a Spawn environment block, at most
// User::MaximumEnvironmentSize bytes, or null for none. Unless flags has User::SpawnBackground,
// the child becomes the foreground process that receives console input. With options the child is
// a SpawnWith's: it is refused with SpawnStatus::Refused before any process exists unless
// Security::Derive allows its identity and rights, and an inherited descriptor, its working
// directory and its file mask follow the request.
SpawnStatus Spawn(const char* command_line, const char* environment, ProcessId parent,
                  uint64_t flags, ProcessId* process_id, SpawnOptions* options = nullptr);
// Waits for a spawned process to exit, then releases its task and memory and returns console
// input to its parent.
bool Wait(ProcessId process_id, uint64_t* exit_status);
// For shutdown: from now on Spawn fails with ShuttingDown, for good (a shutdown does not return).
// Marks every process except caller and its ancestors for termination, again at every tick (a
// process in the middle of Spawn or ThreadCreate, or one init restarted, is caught by a later
// pass), and waits up to two seconds for them to exit. False if some are still running.
bool StopOtherProcesses(ProcessId caller);
// Ctrl+C or Ctrl+Z: sends signal to the group's job. Returns false when only the session leader
// is in it.
bool InterruptGroup(uint64_t group, int signal);
// The group's leader, or "kernel" for group 0.
void ForegroundProgramName(uint64_t group, char* buffer, size_t capacity);

} // namespace FeatherOS::Process

#endif
