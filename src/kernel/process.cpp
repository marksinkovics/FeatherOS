#include "process.h"

#include "kernel/arch/cpu_features.h"
#include "kernel/perf.h"
#include "user/profile_abi.h"
#include "kernel/arch/power.h"
#include "kernel/arch/thread_pointer.h"
#include "kernel/arch/trace_registers.h"
#include "kernel/config.h"
#include "kernel/console.h"
#include "kernel/cpu.h"
#include "kernel/files.h"
#include "kernel/futex.h"
#include "kernel/crash_log.h"
#include "kernel/log_ring.h"
#include "kernel/filesystem/path.h"
#include "kernel/filesystem/procfs.h"
#include "kernel/filesystem/tmpfs.h"
#include "kernel/filesystem/vfs.h"
#include "kernel/framebuffer/graphics_mode.h"
#include "kernel/ipc/local_socket_calls.h"
#include "kernel/memory/heap.h"
#include "kernel/memory/memory_object.h"
#include "kernel/memory/page_allocator.h"
#include "kernel/memory/user_copy.h"
#include "kernel/memory/user_mappings.h"
#ifdef FEATHEROS_PROBE
#include "kernel/network/device.h"
#endif
#include "kernel/network/interface.h"
#include "kernel/network/settings.h"
#include "kernel/panic.h"
#include "kernel/poll.h"
#include "kernel/power.h"
#include "kernel/process_arguments.h"
#include "kernel/random.h"
#include "kernel/scheduler.h"
#include "kernel/security/credentials.h"
#include "kernel/security/signal_rule.h"
#include "kernel/security/derive.h"
#include "kernel/security/rights.h"
#include "kernel/security/spawn_request.h"
#include "kernel/security/trace_rule.h"
#include "kernel/security/view.h"
#include "kernel/smp.h"
#include "kernel/storage/disk.h"
#include "kernel/storage/page_cache.h"
#include "kernel/string/memory_functions.h"
#include "kernel/sync/spinlock.h"
#include "kernel/syscall.h"
#include "kernel/terminal/pseudo_terminal.h"
#include "kernel/terminal/terminal.h"
#include "kernel/thread_local_storage.h"
#include "kernel/thread_stacks.h"
#include "kernel/time/timer.h"
#include "kernel/time/wall_clock.h"
#include "kernel/usb/device.h"
#if defined(ARCH_x86_64)
#include "kernel/arch/x86_64/exceptions.h"
#elif defined(ARCH_aarch64)
#include "kernel/arch/aarch64/exceptions.h"
#endif

#include <new>
#include <utility>
#include <stddef.h>

namespace FeatherOS::Process
{

constexpr uint64_t LazyWindowPages = 16;

struct LazySegment
{
    uint64_t start;
    uint64_t end;
    uint64_t address;
    uint64_t file_offset;
    uint64_t file_size;
    uint32_t flags;
};

// Read-only file-backed segments of a big program, mapped page by page on first touch. The
// executable stays open for the process's life, which keeps writers out of it (SyscallErrorBusy).
struct LazyImage
{
    Files::ProgramFile file;
    // One read at a time: the file has a seek position, and buffer holds the window being filled.
    Sync::Mutex read_lock;
    uint8_t* buffer = nullptr;
    uint32_t count = 0;
    LazySegment segments[ELF::MaximumLoadSegments] = {};
};

namespace
{

// User::DefaultPageLimit covers every user page: ELF segments, the heap, the stacks, and the
// arguments block.
static_assert(User::MaximumPageLimit <= UINT32_MAX);
// File bytes pass through a kernel buffer of this size on their way to a program's pages.
constexpr uint64_t ProgramLoadBufferSize = 64 * 1024;
// Read-only segments of at least this size are filled on demand; smaller programs load whole.
constexpr uint64_t LazyMinimumSegmentSize = 1024 * 1024;
constexpr size_t MaximumCommandNameLength = 32;
// Room for the shell's prompt, which shows its working directory.
constexpr size_t MaximumPromptLength = User::MaximumPathLength + 8;
// init, and so the shell, start in /home, or in / on a disk without one.
constexpr char HomeDirectory[] = "/home";
// What the kernel's own first process starts with, and what a child inherits.
constexpr uint32_t DefaultFileMask = 022;

// Where a program named without a '/' is found.
constexpr char SystemDirectory[] = "/system";

#if defined(ARCH_x86_64)
constexpr uint16_t UserMachine = ELF::MachineX86_64;
#elif defined(ARCH_aarch64)
constexpr uint16_t UserMachine = ELF::MachineAArch64;
#endif

constinit Sync::SpinLock process_lock;
// Set once by StopOtherProcesses. Spawn tests it in the hold of process_lock that publishes the
// new record, so a record is either seen by the shutdown's scans or never made.
bool shutting_down GUARDED_BY(process_lock) = false;

struct ProcessRecord;

// A change the parent's Wait has not reported yet.
enum class Report : uint8_t
{
    None,
    Stopped,
    Continued,
};

// A thread other than the main one, whose context is in the process's program. A slot is free
// while id is 0; its stack slot is the slot's index plus one.
struct ThreadRecord
{
    ProcessRecord* process;
    uint64_t id;
    // 0 until the task exists.
    Scheduler::TaskId task;
    uint64_t entry;
    uint64_t block;
    uint64_t stack_pointer;
    // Set while a thread, or the exiting process, waits for this one to end.
    bool joining;
    // Nobody will join it: its slot is reclaimed once it has ended.
    bool detached;
    UserExecutionContext context;
};

struct ProcessRecord
{
    ProcessRecord* next GUARDED_BY(process_lock);
    ProcessId id;
    ProcessId parent GUARDED_BY(process_lock);
    // Ctrl+C and terminal input go to every process in the foreground group.
    ProcessId group GUARDED_BY(process_lock);
    // The leader's process ID. A session leader's descendants form Ctrl+C jobs.
    ProcessId session GUARDED_BY(process_lock);
    // The session's controlling terminal, or null; it changes under the process lock.
    Terminals::Terminal* terminal GUARDED_BY(process_lock);
    // The tick the process was spawned at, for ps.
    uint64_t start_tick;
    uint32_t live_children GUARDED_BY(process_lock);
    // Spawn fails with NoResources at this many; set at creation, never inherited
    // (ResourceChildren).
    uint32_t child_limit GUARDED_BY(process_lock);
    Scheduler::TaskId task;
    char name[MaximumCommandNameLength + 1];
    Files::Table files;
    // Relative paths in file syscalls start here; children inherit it.
    char working_directory[User::MaximumPathLength];
    // Constructed by LinkLocked, so a record other processes can see always has credentials. Its
    // threads share it; a syscall works from one Snapshot of it.
    Security::Slot credentials GUARDED_BY(process_lock);
    // Confined only: the id of the first process whose view an unconfined parent chose. Every
    // descendant keeps it, narrowed views included, so a revocation finds them all
    // (docs/design/folder-grants.md D9). 0 for an unconfined process.
    ProcessId view_origin GUARDED_BY(process_lock);
    uint32_t file_mask GUARDED_BY(process_lock);
    UserProgram program;
    ThreadRecord threads[User::MaximumThreads - 1];
    uint64_t next_thread_id;
    // Set when exit, a fault or a terminating signal ends the process while threads may run.
    bool exiting GUARDED_BY(process_lock);
    uint64_t exit_status GUARDED_BY(process_lock);
    // From a stop signal until SIGCONT; its threads wait on resumed meanwhile.
    bool stopped GUARDED_BY(process_lock);
    int stop_signal GUARDED_BY(process_lock);
    // The thread of the last trace trap.
    uint32_t stop_thread GUARDED_BY(process_lock);
    // The parent that traces this process, or 0 (Trace). SpawnTraced sets trace_start: the process
    // stops before its first instruction.
    ProcessId tracer GUARDED_BY(process_lock);
    bool trace_start GUARDED_BY(process_lock);
    volatile Report report;
    Scheduler::WaitQueue resumed;
    // Waiters that use the record after dropping process_lock. Once it is unlinked, the last of
    // them to leave frees it.
    uint32_t pins GUARDED_BY(process_lock);
    bool unlinked GUARDED_BY(process_lock);
};

uint64_t hhdm_offset = 0;
ProcessRecord* process_list GUARDED_BY(process_lock) = nullptr;
ProcessId next_process_id GUARDED_BY(process_lock) = 1;

volatile uint8_t* PhysicalBytes(uint64_t physical_address)
{
    if (physical_address > UINT64_MAX - hhdm_offset || hhdm_offset + physical_address > UINTPTR_MAX)
    {
        return nullptr;
    }
    return reinterpret_cast<volatile uint8_t*>(
        static_cast<uintptr_t>(hhdm_offset + physical_address));
}

bool AllocateZeroedPage(uint64_t* physical_address)
{
    if (!Memory::AllocatePageFrame(physical_address))
    {
        return false;
    }
    volatile uint8_t* page = PhysicalBytes(*physical_address);
    if (page == nullptr)
    {
        Memory::FreePageFrame(*physical_address);
        return false;
    }
    auto* words = reinterpret_cast<volatile uint64_t*>(page);
    for (uint64_t index = 0; index < Memory::PageSize / sizeof(uint64_t); ++index)
    {
        words[index] = 0;
    }
    return true;
}

bool AllocateProgramPage(UserProgram* program, uint64_t* physical_address)
    REQUIRES(program->memory_lock)
{
    if (!Memory::ChargePagesLocked(*program, 1))
    {
        return false;
    }
    if (!AllocateZeroedPage(physical_address))
    {
        Memory::UnchargePagesLocked(*program, 1);
        return false;
    }
    return true;
}

// For the loader, which maps many pages: the lock is held for one page at a time.
bool AllocateLoaderPage(UserProgram* program, uint64_t* physical_address)
{
    Sync::SpinLockGuard guard(program->memory_lock);
    return AllocateProgramPage(program, physical_address);
}

void NoteImagePages(UserProgram* program, uint64_t virtual_address, uint64_t page_end,
                    uint32_t segment_flags)
{
    const uint64_t page_size = Memory::PageSize;
    if (page_end > program->heap_start)
    {
        program->heap_start = page_end;
    }
    if (program->image_end == 0 || (virtual_address & ~(page_size - 1)) < program->image_start)
    {
        program->image_start = virtual_address & ~(page_size - 1);
    }
    if (page_end > program->image_end)
    {
        program->image_end = page_end;
    }
    program->image_writable =
        program->image_writable || (segment_flags & ELF::SegmentFlagWrite) != 0;
    program->image_executable =
        program->image_executable || (segment_flags & ELF::SegmentFlagExecute) != 0;
}

bool DeferUserSegment(void* context, const ELF::LoadSegment& segment, uint64_t load_bias)
{
    auto* program = static_cast<UserProgram*>(context);
    LazyImage* lazy = program->lazy;
    if (lazy == nullptr || lazy->count == ELF::MaximumLoadSegments)
    {
        return false;
    }
    const uint64_t mask = Memory::PageSize - 1;
    const uint64_t address = segment.virtual_address + load_bias;
    const uint64_t page_end = (address + segment.memory_size + mask) & ~mask;
    uint64_t reserved = (page_end - (address & ~mask)) / Memory::PageSize;
    for (size_t index = 0; index < lazy->count; ++index)
    {
        reserved += (lazy->segments[index].end - lazy->segments[index].start) / Memory::PageSize;
    }
    {
        Sync::SpinLockGuard guard(program->memory_lock);
        if (reserved > program->page_limit - program->mapped_page_count)
        {
            return false;
        }
    }
    lazy->segments[lazy->count++] = {address & ~mask,     page_end,          address,
                                     segment.file_offset, segment.file_size, segment.flags};
    NoteImagePages(program, address, page_end, segment.flags);
    return true;
}

bool MapUserSegmentPages(void* context, uint64_t virtual_address, uint64_t memory_size,
                         uint32_t segment_flags);

bool MapUserSegment(void* context, uint64_t virtual_address, uint64_t memory_size,
                    uint32_t segment_flags)
{
    const uint64_t start = Perf::Now();
    const bool mapped = MapUserSegmentPages(context, virtual_address, memory_size, segment_flags);
    Perf::Add(Perf::Event::ProgramMap, start, memory_size / Memory::PageSize);
    return mapped;
}

bool MapUserSegmentPages(void* context, uint64_t virtual_address, uint64_t memory_size,
                         uint32_t segment_flags)
{
    auto* program = static_cast<UserProgram*>(context);
    if (memory_size == 0)
    {
        return true;
    }
    // Segments are copied through their own addresses, so they must lie in user space.
    if (program == nullptr || (segment_flags & ELF::SegmentFlagRead) == 0 ||
        virtual_address >= UserAddressLimit || memory_size > UserAddressLimit - virtual_address)
    {
        return false;
    }

    const uint64_t page_size = Memory::PageSize;
    uint64_t page_address = virtual_address & ~(page_size - 1);
    const uint64_t segment_end = virtual_address + memory_size;
    const uint64_t page_end = (segment_end + page_size - 1) & ~(page_size - 1);
    const Memory::PageFlags page_flags =
        Memory::PageFlags::Read | Memory::PageFlags::Write | Memory::PageFlags::User;

    while (page_address < page_end)
    {
        uint64_t physical_address;
        if (!AllocateLoaderPage(program, &physical_address))
        {
            return false;
        }
        if (!Memory::MapPage(program->address_space, page_address, physical_address, page_flags))
        {
            Memory::FreePageFrame(physical_address);
            return false;
        }
        page_address += page_size;
    }
    NoteImagePages(program, virtual_address, page_end, segment_flags);
    return true;
}

// Segments are written through their physical pages, not their user addresses: reading the
// program file may block, and the task resumes with its own address space active, not the new
// program's. A null source writes zeros.
bool WriteProgramBytes(UserProgram* program, uint64_t virtual_address, const uint8_t* source,
                       uint64_t size)
{
    if (program == nullptr || virtual_address >= UserAddressLimit ||
        size > UserAddressLimit - virtual_address)
    {
        return false;
    }
    while (size > 0)
    {
        const uint64_t page = virtual_address & ~(Memory::PageSize - 1);
        const uint64_t offset = virtual_address - page;
        const uint64_t chunk = Memory::PageSize - offset < size ? Memory::PageSize - offset : size;
        uint64_t physical_address;
        bool writable;
        if (!Memory::TranslateUserPage(program->address_space, page, &physical_address, &writable))
        {
            return false;
        }
        volatile uint8_t* bytes = PhysicalBytes(physical_address);
        if (bytes == nullptr)
        {
            return false;
        }
        auto* destination = const_cast<uint8_t*>(bytes + offset);
        if (source != nullptr)
        {
            memcpy(destination, source, chunk);
            source += chunk;
        }
        else
        {
            memset(destination, 0, chunk);
        }
        virtual_address += chunk;
        size -= chunk;
    }
    return true;
}

bool CopyUserSegment(void* context, uint64_t virtual_address, const uint8_t* source, uint64_t size)
{
    const uint64_t start = Perf::Now();
    const bool copied = source != nullptr && WriteProgramBytes(static_cast<UserProgram*>(context),
                                                               virtual_address, source, size);
    Perf::Add(Perf::Event::ProgramCopy, start, size);
    return copied;
}

bool ZeroUserSegment(void* context, uint64_t virtual_address, uint64_t size)
{
    return WriteProgramBytes(static_cast<UserProgram*>(context), virtual_address, nullptr, size);
}

bool ProtectUserSegment(void* context, uint64_t virtual_address, uint64_t memory_size,
                        uint32_t segment_flags)
{
    auto* program = static_cast<UserProgram*>(context);
    if (program == nullptr || (segment_flags & ELF::SegmentFlagRead) == 0 ||
        virtual_address > UINT64_MAX - memory_size)
    {
        return false;
    }
    if (memory_size == 0)
    {
        return true;
    }

    const uint64_t page_size = Memory::PageSize;
    uint64_t page_address = virtual_address & ~(page_size - 1);
    const uint64_t segment_end = virtual_address + memory_size;
    if (segment_end > UINT64_MAX - (page_size - 1))
    {
        return false;
    }
    const uint64_t page_end = (segment_end + page_size - 1) & ~(page_size - 1);
    Memory::PageFlags page_flags = Memory::PageFlags::Read | Memory::PageFlags::User;
    if ((segment_flags & ELF::SegmentFlagWrite) != 0)
    {
        page_flags = page_flags | Memory::PageFlags::Write;
    }
    if ((segment_flags & ELF::SegmentFlagExecute) != 0)
    {
        page_flags = page_flags | Memory::PageFlags::Execute;
    }

    while (page_address < page_end)
    {
        if (!Memory::ProtectPage(program->address_space, page_address, page_flags))
        {
            return false;
        }
        page_address += page_size;
    }
    return true;
}

// Maps a zeroed page of a thread stack slot unless one is there; memory_lock must be held.
bool MapStackPageLocked(UserProgram* program, uint64_t page_address) REQUIRES(program->memory_lock)
{
    uint64_t physical_address;
    bool writable;
    // Another CPU may have mapped it first; any other page there is not the stack's.
    if (Memory::TranslateUserPage(program->address_space, page_address, &physical_address,
                                  &writable))
    {
        return writable;
    }
    if (!AllocateProgramPage(program, &physical_address))
    {
        return false;
    }
    if (!Memory::MapPage(program->address_space, page_address, physical_address,
                         Memory::PageFlags::Read | Memory::PageFlags::Write |
                             Memory::PageFlags::User))
    {
        Memory::FreePageFrame(physical_address);
        Memory::UnchargePagesLocked(*program, 1);
        return false;
    }
    return true;
}

// Maps the page at address if it lies in the stack of a thread in use, as a user-mode fault would.
bool GrowStackLocked(UserProgram* program, uint64_t address) REQUIRES(program->memory_lock)
{
    uint32_t slot;
    return ThreadStacks::FindInUse(program->layout.stack_top, UserStackRegionPages,
                                   User::MaximumThreads, program->stack_slots, address, &slot) &&
           MapStackPageLocked(program, address & ~(Memory::PageSize - 1));
}

// Builds a thread's TLS area at the top of its stack slot: the program's template, zeros up to
// the block's size, and the control block, cleared first since a reused slot holds the last
// thread's data. The program's address space must be active. The thread's stack starts below
// *area_bottom.
bool SetUpThreadArea(UserProgram* program, uint64_t slot_top, uint64_t* thread_pointer,
                     uint64_t* area_bottom)
{
#if defined(ARCH_x86_64)
    constexpr auto Variant = ThreadLocalStorage::Variant::BlockBelowPointer;
#elif defined(ARCH_aarch64)
    constexpr auto Variant = ThreadLocalStorage::Variant::BlockAbovePointer;
#endif
    ThreadLocalStorage::Layout layout;
    if (!ThreadLocalStorage::Place(Variant, slot_top, program->tls_memory_size,
                                   program->tls_alignment, &layout))
    {
        return false;
    }
    {
        Sync::SpinLockGuard guard(program->memory_lock);
        for (uint64_t page = layout.bottom & ~(Memory::PageSize - 1); page < slot_top;
             page += Memory::PageSize)
        {
            if (!MapStackPageLocked(program, page))
            {
                return false;
            }
        }
    }
    auto* area = reinterpret_cast<volatile uint8_t*>(static_cast<uintptr_t>(layout.bottom));
    const auto* source =
        reinterpret_cast<const volatile uint8_t*>(static_cast<uintptr_t>(program->tls_template));
    const uint64_t block_offset = layout.block - layout.bottom;
    const Arch::CpuFeatures::UserAccessWindow user_access;
    for (uint64_t index = 0; index < slot_top - layout.bottom; ++index)
    {
        area[index] = 0;
    }
    for (uint64_t index = 0; index < program->tls_file_size; ++index)
    {
        area[block_offset + index] = source[index];
    }
#if defined(ARCH_x86_64)
    // The x86-64 ABI reads the thread pointer back from its first word, as %fs:0.
    auto* self =
        reinterpret_cast<volatile uint64_t*>(static_cast<uintptr_t>(layout.thread_pointer));
    *self = layout.thread_pointer;
#endif
    *thread_pointer = layout.thread_pointer;
    *area_bottom = layout.bottom;
    return true;
}

// An image page in a thread's stack region would be taken for stack, written by the thread's TLS
// setup, and unmapped when the thread is joined. One in the mapping window would collide with a
// mapping.
bool ImageOverlapsReserved(const ELF::Image& image, const UserLayout& layout)
{
    const uint64_t load_bias = image.position_independent ? layout.image_base : 0;
    for (uint16_t index = 0; index < image.load_segment_count; ++index)
    {
        const ELF::LoadSegment& segment = image.segments[index];
        if (segment.virtual_address > UINT64_MAX - load_bias ||
            (segment.virtual_address + load_bias < MapWindowBase + MapWindowSize &&
             segment.virtual_address + load_bias + segment.memory_size > MapWindowBase) ||
            ThreadStacks::Overlaps(layout.stack_top, UserStackRegionPages, User::MaximumThreads,
                                   layout.arguments_address + ArgumentsPages * Memory::PageSize -
                                       layout.stack_top,
                                   segment.virtual_address + load_bias, segment.memory_size))
        {
            return true;
        }
    }
    return false;
}

bool ReadProgramFile(void* context, uint64_t offset, void* buffer, uint64_t size)
{
    const uint64_t start = Perf::Now();
    const bool read = static_cast<Files::ProgramFile*>(context)->ReadAt(offset, buffer, size);
    Perf::Add(Perf::Event::ProgramFileRead, start, size);
    return read;
}

bool MapProgramPages(const ELF::Image& image, const ELF::Source& source,
                     const User::ProgramArguments& arguments, UserProgram* program)
{
    if (!Memory::CreateAddressSpace(&program->address_space))
    {
        return false;
    }
    program->execution_context.address_space_root_physical_address =
        program->address_space.root_physical_address;

    ELF::LoadOperations operations = {
        program, MapUserSegment, CopyUserSegment, ZeroUserSegment, ProtectUserSegment,
    };
    if (program->lazy != nullptr)
    {
        operations.defer = DeferUserSegment;
        operations.defer_minimum_size = LazyMinimumSegmentSize;
    }
    const uint64_t load_bias = image.position_independent ? program->layout.image_base : 0;
    auto* buffer = static_cast<uint8_t*>(Memory::Allocate(ProgramLoadBufferSize));
    const uint64_t load_start = Perf::Now();
    const bool loaded = buffer != nullptr && ELF::LoadSegments(image, source, load_bias, operations,
                                                               buffer, ProgramLoadBufferSize);
    Perf::Add(Perf::Event::ProgramLoad, load_start);
    if (buffer != nullptr)
    {
        Memory::Deallocate(buffer);
    }
    if (!loaded)
    {
        return false;
    }
    if (image.has_tls)
    {
        program->tls_template = image.tls_virtual_address + load_bias;
        program->tls_file_size = image.tls_file_size;
        program->tls_memory_size = image.tls_memory_size;
        program->tls_alignment = image.tls_alignment;
    }

    uint64_t stack_physical_address;
    if (!AllocateLoaderPage(program, &stack_physical_address))
    {
        return false;
    }
    if (!Memory::MapPage(program->address_space, program->layout.stack_top - Memory::PageSize,
                         stack_physical_address,
                         Memory::PageFlags::Read | Memory::PageFlags::Write |
                             Memory::PageFlags::User))
    {
        Memory::FreePageFrame(stack_physical_address);
        return false;
    }

    const auto* argument_bytes = reinterpret_cast<const uint8_t*>(&arguments);
    for (uint64_t page = 0; page < ArgumentsPages; ++page)
    {
        uint64_t arguments_physical_address;
        if (!AllocateLoaderPage(program, &arguments_physical_address))
        {
            return false;
        }
        volatile uint8_t* arguments_page = PhysicalBytes(arguments_physical_address);
        const size_t start = page * Memory::PageSize;
        for (size_t index = start; index < sizeof(arguments) && index < start + Memory::PageSize;
             ++index)
        {
            arguments_page[index - start] = argument_bytes[index];
        }
        if (!Memory::MapPage(program->address_space, program->layout.arguments_address + start,
                             arguments_physical_address,
                             Memory::PageFlags::Read | Memory::PageFlags::User))
        {
            Memory::FreePageFrame(arguments_physical_address);
            return false;
        }
    }

    program->entry_point = image.entry_point + load_bias;
    // The thread area is written through user addresses; nothing blocks from here on.
    if (!Memory::ActivateAddressSpace(program->address_space))
    {
        return false;
    }
    uint64_t stack_start = 0;
    if (!SetUpThreadArea(program, program->layout.stack_top,
                         &program->execution_context.thread_pointer, &stack_start))
    {
        return false;
    }
#if defined(ARCH_x86_64)
    // A function starts with rsp 8 bytes past a 16-byte boundary, as a call leaves it. Code that
    // keeps SSE values on the stack relies on that alignment.
    program->stack_pointer = stack_start - 8;
#else
    program->stack_pointer = stack_start;
#endif
    program->heap_start = Memory::HeapStartOutsideWindow(
        program->heap_start + program->layout.heap_offset * Memory::PageSize);
    program->heap_break = program->heap_start;
    program->argument_pointer = program->layout.arguments_address;
    return true;
}

void ReleaseUserProgram(UserProgram* program)
{
    // DestroyAddressSpace frees every leaf frame it finds, so an object's must be gone (I3).
    if (Memory::HoldsObjectMappings(*program))
    {
        Panic("A process ended with a memory object still mapped");
    }
    Memory::MappedRegion* regions;
    {
        Sync::SpinLockGuard guard(program->memory_lock);
        regions = program->regions.Detach();
    }
    Memory::RegionList::FreeArray(regions);
    if (program->address_space.root_physical_address != 0 &&
        !Memory::DestroyAddressSpace(&program->address_space))
    {
        Panic("Could not release a user program address space");
    }
    program->address_space.root_physical_address = 0;
    if (program->lazy != nullptr)
    {
        LazyImage* lazy = program->lazy;
        program->lazy = nullptr;
        Memory::Deallocate(lazy->buffer);
        lazy->~LazyImage();
        Memory::Deallocate(lazy);
    }
}

// The process's own charges, which Spawn took before it linked the record: one process, the
// record's bytes and every page its program still holds, tables included.
void GiveBackProcess(ProcessRecord* process)
{
    const Accounts::Payer payer = process->program.payer;
    uint64_t pages;
    {
        Sync::SpinLockGuard guard(process->program.memory_lock);
        pages = static_cast<uint64_t>(process->program.mapped_page_count) +
                process->program.table_pages;
    }
    Accounts::Uncharge(payer, Accounts::Resource::UserPages, pages);
    Accounts::Uncharge(payer, Accounts::Resource::KernelBytes, sizeof(ProcessRecord));
    Accounts::Uncharge(payer, Accounts::Resource::Processes, 1);
}

void RemoveProcess(ProcessRecord* process)
{
    bool release;
    const Security::Credentials* credentials;
    {
        Sync::SpinLockGuard guard(process_lock);
        for (ProcessRecord* parent = process_list; parent != nullptr; parent = parent->next)
        {
            if (parent->id == process->parent && parent->live_children > 0)
            {
                --parent->live_children;
            }
        }
        for (ProcessRecord** link = &process_list; *link != nullptr; link = &(*link)->next)
        {
            if (*link == process)
            {
                *link = process->next;
                break;
            }
        }
        process->unlinked = true;
        release = process->pins == 0;
        credentials = process->credentials.Detach();
    }
    // The program's frames are gone before any caller gets here. Nothing is freed or allocated
    // under accounts_lock, and each charge goes back to the payer that took it.
    GiveBackProcess(process);
    // The last reference frees the object, which a spinlock must not wait for (I19).
    Security::Release(credentials);
    if (release)
    {
        Memory::Deallocate(process);
    }
}

void UnpinProcess(ProcessRecord* process)
{
    bool release;
    {
        Sync::SpinLockGuard guard(process_lock);
        --process->pins;
        release = process->unlinked && process->pins == 0;
    }
    if (release)
    {
        Memory::Deallocate(process);
    }
}

ProcessRecord* FindProcessLocked(ProcessId process_id) REQUIRES(process_lock)
{
    for (ProcessRecord* process = process_list; process != nullptr; process = process->next)
    {
        if (process->id == process_id)
        {
            return process;
        }
    }
    return nullptr;
}

// A record becomes visible with its credentials or not at all: until it is linked another process
// cannot find it, and after it, every judgment of it already has them.
void LinkLocked(ProcessRecord* process, Security::Snapshot& credentials) REQUIRES(process_lock)
{
    if (!credentials)
    {
        Panic("A process was linked without credentials");
    }
    new (&process->credentials) Security::Slot(credentials.Detach());
    process->next = process_list;
    process_list = process;
}

// The caller's credentials, which stay one object until the snapshot is dropped. Empty only for a
// process that is gone. Drop the result with no spinlock held (I19).
Security::Snapshot TakeCredentials(const ProcessRecord* process)
{
    Sync::SpinLockGuard guard(process_lock);
    return process->credentials.Take();
}

// The credentials and the file mask a file call decides on, from one hold of process_lock so they
// belong together. The credentials are empty only for a process that is gone.
struct CallerView
{
    Security::Snapshot credentials;
    uint32_t file_mask;
    Accounts::Payer payer;

    Files::Caller Get() const
    {
        return {credentials.Get(), file_mask, payer};
    }
};

CallerView TakeCaller(const ProcessRecord* process)
{
    Sync::SpinLockGuard guard(process_lock);
    return {process->credentials.Take(), process->file_mask, process->program.payer};
}

// Replaces the caller's credentials by what `derive` makes of the ones it sees: another thread may
// change them meanwhile, in which case the change is made again from the new ones, so no thread's
// cut is lost (ReplaceIf).
template <typename Derive> uint64_t ChangeCredentials(ProcessRecord* process, Derive derive)
{
    for (;;)
    {
        const Security::Snapshot current = TakeCredentials(process);
        if (!current)
        {
            return User::SyscallErrorNotPermitted;
        }
        const Security::Derived derived = derive(*current);
        if (derived.credentials == nullptr)
        {
            return derived.error;
        }
        bool replaced;
        {
            Sync::SpinLockGuard guard(process_lock);
            replaced = process->credentials.ReplaceIf(current, derived.credentials);
        }
        if (replaced)
        {
            return 0;
        }
        Security::Release(derived.credentials);
    }
}

// Keeps a record readable while its holder waits for the process, which another thread of the
// parent may reap meanwhile.
class ProcessPin
{
public:
    ProcessPin() = default;
    ProcessPin(const ProcessPin&) = delete;
    ProcessPin& operator=(const ProcessPin&) = delete;
    ~ProcessPin()
    {
        if (record_ != nullptr)
        {
            UnpinProcess(record_);
        }
    }

    // The record of process_id, or null when there is none or parent is not 0 and not its parent.
    ProcessRecord* Acquire(ProcessId process_id, ProcessId parent = 0)
    {
        Sync::SpinLockGuard guard(process_lock);
        ProcessRecord* process = FindProcessLocked(process_id);
        if (process == nullptr || (parent != 0 && process->parent != parent))
        {
            return nullptr;
        }
        ++process->pins;
        record_ = process;
        return process;
    }

private:
    ProcessRecord* record_ = nullptr;
};

bool DescendsFromLocked(const ProcessRecord* process, ProcessId ancestor) REQUIRES(process_lock)
{
    for (; process != nullptr; process = FindProcessLocked(process->parent))
    {
        if (process->id == ancestor)
        {
            return true;
        }
    }
    return false;
}

void SendSignalLocked(ProcessRecord* process, int signal);

// Every thread wakes, so whichever one waits in Wait sees a child's report.
void WakeThreadsLocked(const ProcessRecord& process) REQUIRES(process_lock)
{
    Scheduler::WakeTask(process.task);
    for (const ThreadRecord& thread : process.threads)
    {
        if (thread.task != 0)
        {
            Scheduler::WakeTask(thread.task);
        }
    }
}

void SetStoppedLocked(ProcessRecord* process, bool stopped) REQUIRES(process_lock)
{
    process->stopped = stopped;
    process->program.execution_context.stopped = stopped;
    for (ThreadRecord& thread : process->threads)
    {
        if (thread.id != 0)
        {
            thread.context.stopped = stopped;
        }
    }
}

void ReportToParentLocked(ProcessRecord* process, Report report) REQUIRES(process_lock)
{
    // A stop belongs to the tracer when it is not the parent; the parent has no Wait to answer.
    if (report == Report::Stopped && process->tracer != 0 && process->tracer != process->parent)
    {
        return;
    }
    process->report = report;
    ProcessRecord* parent = FindProcessLocked(process->parent);
    if (parent != nullptr)
    {
        SendSignalLocked(parent, User::SignalChild);
        WakeThreadsLocked(*parent);
    }
}

// No member has a parent in another group of the same session, so nobody there could continue
// the group, and the terminal's stop signals leave it running.
bool GroupOrphanedLocked(ProcessId group, ProcessId session) REQUIRES(process_lock)
{
    for (const ProcessRecord* member = process_list; member != nullptr; member = member->next)
    {
        const ProcessRecord* parent =
            member->group == group ? FindProcessLocked(member->parent) : nullptr;
        if (parent != nullptr && parent->group != group && parent->session == session)
        {
            return false;
        }
    }
    return true;
}

// Wakes the process if it sleeps or waits, so blocking calls can give up for the signal.
void SendSignalLocked(ProcessRecord* process, int signal) REQUIRES(process_lock)
{
    // The task exists only once the program has loaded; before that there is nothing to signal.
    if (process->task == 0)
    {
        return;
    }
    // SIGCONT continues the process whatever its action, which only decides whether a handler
    // runs as well.
    if (signal == User::SignalContinue && process->stopped && process->tracer == 0)
    {
        SetStoppedLocked(process, false);
        Scheduler::WakeAll(process->resumed);
        ReportToParentLocked(process, Report::Continued);
    }
    // SIGKILL reaches every thread; other signals go to the main thread, or the first live one.
    const bool main_running = Scheduler::GetState(process->task) != Scheduler::TaskState::Complete;
    if (signal == User::SignalKill || main_running)
    {
        Signals::Send(&process->program.execution_context.signals, signal);
        Scheduler::WakeTask(process->task);
    }
    for (ThreadRecord& thread : process->threads)
    {
        if (thread.task == 0 || (signal != User::SignalKill && Scheduler::GetState(thread.task) ==
                                                                   Scheduler::TaskState::Complete))
        {
            continue;
        }
        Signals::Send(&thread.context.signals, signal);
        Scheduler::WakeTask(thread.task);
        if (signal != User::SignalKill && !main_running)
        {
            return;
        }
    }
}

void RequestKillLocked(ProcessRecord* process) REQUIRES(process_lock)
{
    SendSignalLocked(process, User::SignalKill);
}

// The calling thread's context; its process is the syscall context.
UserExecutionContext* CallerContext()
{
    return static_cast<UserExecutionContext*>(Scheduler::CurrentUserContext());
}

// A signal the caller would take, such as SIGINT from Ctrl+C; blocking calls then give up. It
// takes no locks, so the scheduler may call it with its own lock held.
bool CallerInterrupted()
{
    const auto* context = static_cast<const UserExecutionContext*>(Scheduler::CurrentUserContext());
    return context != nullptr && Signals::Deliverable(context->signals) != 0;
}

bool CallerInterruptedWhileWaiting(const void*)
{
    return CallerInterrupted();
}

Terminals::Terminal* ConsoleTerminal()
{
    return Console::Terminal();
}

// A process changes its own session and group under the process lock, so it reads them without
// it; other processes read them under the lock.
ProcessId OwnSession(const ProcessRecord& process) NO_THREAD_SAFETY_ANALYSIS
{
    return process.session;
}

ProcessId OwnGroup(const ProcessRecord& process) NO_THREAD_SAFETY_ANALYSIS
{
    return process.group;
}

bool IsSessionLeader(const ProcessRecord& process)
{
    return OwnSession(process) == process.id;
}

// Takes and drops its own snapshot, so it may not run under a spinlock (I19). A process that is
// gone is no real root.
Terminals::Caller CallerOf(const ProcessRecord& process)
{
    const Security::Snapshot credentials = TakeCredentials(&process);
    return Terminals::CallerFor(OwnSession(process), OwnGroup(process), credentials.Get());
}

// The terminal and its generation from one hold of process_lock: a process still pointing at the
// terminal there belongs to a session whose hang-up has not run, so the generation is the one its
// descriptors share. Read apart, a hang-up between the two would stamp a new descriptor current.
Files::Controlling ControllingTerminal(const ProcessRecord& process)
{
    Sync::SpinLockGuard guard(process_lock);
    if (process.terminal == nullptr)
    {
        return {};
    }
    return {process.terminal, process.terminal->Generation()};
}

// A read (SIGTTIN) or a change (SIGTTOU) of terminal by the calling thread: 0 to go ahead,
// SyscallErrorInterrupted once signal went to a background caller's group, or
// SyscallErrorInputOutput.
uint64_t CheckBackgroundAccess(const ProcessRecord& process, Terminals::Terminal* terminal,
                               int signal)
{
    const uint64_t group = terminal->AccessGroup(CallerOf(process));
    // Never a signal for a caller whose session this is not.
    if (group == Terminals::Outsider)
    {
        return User::SyscallErrorInputOutput;
    }
    if (terminal->InForeground(group))
    {
        return 0;
    }
    const Signals::State& signals = CallerContext()->signals;
    const bool declined = signals.actions[signal].handler == User::SignalIgnore ||
                          (signals.blocked & Signals::Bit(signal)) != 0;
    Sync::SpinLockGuard guard(process_lock);
    switch (Terminals::DecideBackgroundAccess(signal, declined,
                                              GroupOrphanedLocked(process.group, process.session)))
    {
    case Terminals::BackgroundAccess::Allowed:
        return 0;
    case Terminals::BackgroundAccess::Fail:
        return User::SyscallErrorInputOutput;
    case Terminals::BackgroundAccess::Signal:
        break;
    }
    for (ProcessRecord* member = process_list; member != nullptr; member = member->next)
    {
        if (member->group == process.group)
        {
            SendSignalLocked(member, signal);
        }
    }
    return User::SyscallErrorInterrupted;
}

// A process may use its own group, or one that holds one of its children in its session.
bool GroupJoinableLocked(const ProcessRecord& caller, ProcessId group) REQUIRES(process_lock)
{
    if (group == caller.group)
    {
        return true;
    }
    for (const ProcessRecord* other = process_list; other != nullptr; other = other->next)
    {
        if (other->group == group && other->parent == caller.id && other->session == caller.session)
        {
            return true;
        }
    }
    return false;
}

bool GroupInSessionLocked(ProcessId session, ProcessId group) REQUIRES(process_lock)
{
    for (const ProcessRecord* other = process_list; other != nullptr; other = other->next)
    {
        if (other->group == group && other->session == session)
        {
            return true;
        }
    }
    return false;
}

// A session leader without a controlling terminal takes the first one it opens, or the one its
// Spawn gave it at descriptor 0.
void AcquireTerminal(ProcessRecord* process, uint64_t descriptor)
{
    Files::TerminalUse use;
    if (Files::FindTerminal(&process->files, descriptor, &use) != 0)
    {
        return;
    }
    Terminals::Terminal* const terminal = use.terminal;
    {
        Sync::SpinLockGuard guard(process_lock);
        if (!IsSessionLeader(*process) || process->terminal != nullptr ||
            !terminal->Acquire(process->session, process->group, use.generation, use.readable))
        {
            return;
        }
        process->terminal = terminal;
    }
    Console::NotifyStatusChanged();
}

// When a session leader exits, its terminal is no longer anyone's controlling terminal, and the
// descriptors opened on it so far end (Terminal::Release). Does nothing for a process that does not
// lead a session. This runs before SIGCHLD and before the task ends, so init, which Wait wakes
// after that, opens the console again at the new generation (K3).
void ReleaseSession(const ProcessRecord& process)
{
    {
        Sync::SpinLockGuard guard(process_lock);
        if (!IsSessionLeader(process) || process.terminal == nullptr)
        {
            return;
        }
        process.terminal->Release(process.session);
        for (ProcessRecord* other = process_list; other != nullptr; other = other->next)
        {
            if (other->session == process.session)
            {
                other->terminal = nullptr;
            }
        }
    }
    Poll::Notify();
    Console::NotifyStatusChanged();
}

bool BuildProgramPath(const char* program, const char* working_directory,
                      char (&path)[Path::MaximumLength])
{
    bool named = true;
    for (const char* character = program; *character != '\0'; ++character)
    {
        named = named && *character != '/';
    }
    return Path::Join(named ? SystemDirectory : working_directory, program, path);
}

// The last part of the program's path, as much as fits.
void SetProcessName(ProcessRecord* process, const char* program)
{
    const char* name = program;
    for (const char* character = program; *character != '\0'; ++character)
    {
        if (*character == '/' && character[1] != '\0')
        {
            name = character + 1;
        }
    }
    size_t length = 0;
    for (; name[length] != '\0' && name[length] != '/' && length < MaximumCommandNameLength;
         ++length)
    {
        process->name[length] = name[length];
    }
    process->name[length] = '\0';
}

const LazySegment* FindLazySegment(const LazyImage* lazy, uint64_t page)
{
    for (uint32_t index = 0; index < lazy->count; ++index)
    {
        if (page >= lazy->segments[index].start && page < lazy->segments[index].end)
        {
            return &lazy->segments[index];
        }
    }
    return nullptr;
}

bool PageMapped(UserProgram* program, uint64_t page)
{
    uint64_t physical_address;
    bool writable;
    Sync::SpinLockGuard guard(program->memory_lock);
    return Memory::TranslateUserPage(program->address_space, page, &physical_address, &writable);
}

// Maps the page holding address, and the pages around it that share one file read. False when
// the address is not in a lazy segment, or the file cannot be read, or the page limit or memory
// is out. No spinlock is held on entry: the file read may block.
bool PopulateLazyPage(UserProgram* program, uint64_t address)
{
    LazyImage* lazy = program->lazy;
    const uint64_t mask = Memory::PageSize - 1;
    const uint64_t page = address & ~mask;
    const LazySegment* segment = lazy != nullptr ? FindLazySegment(lazy, page) : nullptr;
    if (segment == nullptr)
    {
        return false;
    }
    if (PageMapped(program, page))
    {
        return true;
    }
    const uint64_t start = Perf::Now();
    Sync::MutexGuard guard(lazy->read_lock);
    constexpr uint64_t WindowBytes = LazyWindowPages * Memory::PageSize;
    if (lazy->buffer == nullptr)
    {
        lazy->buffer = static_cast<uint8_t*>(Memory::Allocate(WindowBytes));
        if (lazy->buffer == nullptr)
        {
            return false;
        }
    }
    const uint64_t first =
        (page & ~(WindowBytes - 1)) > segment->start ? (page & ~(WindowBytes - 1)) : segment->start;
    const uint64_t last = first + WindowBytes < segment->end ? first + WindowBytes : segment->end;
    const uint64_t file_end = segment->address + segment->file_size;
    const uint64_t from = first > segment->address ? first : segment->address;
    const uint64_t to = last < file_end ? last : file_end;
    if (from < to && !lazy->file.ReadAt(segment->file_offset + (from - segment->address),
                                        lazy->buffer + (from - first), to - from))
    {
        return false;
    }
    Memory::PageFlags flags = Memory::PageFlags::Read | Memory::PageFlags::User;
    if ((segment->flags & ELF::SegmentFlagExecute) != 0)
    {
        flags = flags | Memory::PageFlags::Execute;
    }
    uint64_t filled = 0;
    bool target_mapped = false;
    for (uint64_t current = first; current < last; current += Memory::PageSize)
    {
        Sync::SpinLockGuard lock(program->memory_lock);
        uint64_t physical_address;
        bool writable;
        if (Memory::TranslateUserPage(program->address_space, current, &physical_address,
                                      &writable))
        {
            target_mapped = target_mapped || current == page;
            continue;
        }
        if (!AllocateProgramPage(program, &physical_address))
        {
            break;
        }
        volatile uint8_t* frame = PhysicalBytes(physical_address);
        const uint64_t copy_from = current > from ? current : from;
        const uint64_t copy_to = current + Memory::PageSize < to ? current + Memory::PageSize : to;
        if (frame != nullptr && copy_from < copy_to)
        {
            memcpy(const_cast<uint8_t*>(frame) + (copy_from - current),
                   lazy->buffer + (copy_from - first), copy_to - copy_from);
        }
        if (frame == nullptr ||
            !Memory::MapPage(program->address_space, current, physical_address, flags))
        {
            Memory::FreePageFrame(physical_address);
            Memory::UnchargePagesLocked(*program, 1);
            break;
        }
        ++filled;
        target_mapped = target_mapped || current == page;
    }
    Perf::Add(Perf::Event::LazyFill, start, filled);
    return target_mapped;
}

void PopulateUserPage(void* context, uint64_t page_address)
{
    PopulateLazyPage(static_cast<UserProgram*>(context), page_address);
}

// User pointers are resolved through the process page tables and accessed through the direct
// map one page at a time, with the memory lock held, so a concurrent unmap cannot free a frame
// that a copy still uses and invalid or kernel addresses fail cleanly. An untouched page of a
// stack in use is mapped on the way, since the program's own access would have mapped it. UserCopy
// calls this with the lock held, which the analysis cannot follow through the pointer.
volatile uint8_t* ResolveUserPage(void* context, uint64_t page_address,
                                  bool write) NO_THREAD_SAFETY_ANALYSIS
{
    auto* program = static_cast<UserProgram*>(context);
    uint64_t physical_address;
    bool writable;
    if (!Memory::TranslateUserPage(program->address_space, page_address, &physical_address,
                                   &writable) &&
        !(GrowStackLocked(program, page_address) &&
          Memory::TranslateUserPage(program->address_space, page_address, &physical_address,
                                    &writable)))
    {
        return nullptr;
    }
    return write && !writable ? nullptr : PhysicalBytes(physical_address);
}

// Resolves a page for a read even when it is read-only, which a forced trace write then writes.
volatile uint8_t* ResolveUserPageForced(void* context, uint64_t page_address,
                                        bool) NO_THREAD_SAFETY_ANALYSIS
{
    return ResolveUserPage(context, page_address, false);
}

Memory::UserCopy::Target ForcedCopyTarget(const ProcessRecord& process)
{
    return {&process.program.memory_lock, const_cast<UserProgram*>(&process.program),
            ResolveUserPageForced, PopulateUserPage};
}

Memory::UserCopy::Target CopyTarget(const ProcessRecord& process)
{
    return {&process.program.memory_lock, const_cast<UserProgram*>(&process.program),
            ResolveUserPage, PopulateUserPage};
}

bool UserRangeWritable(const ProcessRecord& process, uint64_t address, uint64_t size)
{
    return Memory::UserCopy::RangeMapped(CopyTarget(process), address, size, true);
}

bool UserRangeReadable(const ProcessRecord& process, uint64_t address, uint64_t size)
{
    return Memory::UserCopy::RangeMapped(CopyTarget(process), address, size, false);
}

bool CopyFromUser(const ProcessRecord& process, uint64_t address, void* destination, size_t size)
{
    return Memory::UserCopy::CopyIn(CopyTarget(process), address, destination, size);
}

bool CopyToUser(const ProcessRecord& process, uint64_t address, const void* source, size_t size)
{
    return Memory::UserCopy::CopyOut(CopyTarget(process), address, source, size);
}

// 0, SyscallErrorBadAddress, or SyscallErrorInvalidArgument when no terminator fits.
uint64_t CopyStringFromUser(const ProcessRecord& process, uint64_t address, char* buffer,
                            size_t capacity)
{
    return Memory::UserCopy::CopyStringIn(CopyTarget(process), address, buffer, capacity);
}

// A path argument as the program passed it and once joined to the working directory; syscalls
// keep it on the heap, since a kernel stack has no room for several along the filesystem's call
// chains. Files walks the joined path, links and all.
struct UserPath
{
    char text[User::MaximumPathLength];
    char resolved[Path::MaximumLength];
};

// Copies a path argument and joins it to the process's working directory into path->resolved. A
// path without a terminator in its first MaximumPathLength bytes, or one too long once joined,
// fails with SyscallErrorNameTooLong.
uint64_t CopyPathFromUser(const ProcessRecord& process, uint64_t address,
                          const Memory::HeapObject<UserPath>& path)
{
    if (!path)
    {
        return User::SyscallErrorNoMemory;
    }
    const uint64_t copied = CopyStringFromUser(process, address, path->text, sizeof(path->text));
    if (copied == User::SyscallErrorBadAddress)
    {
        return copied;
    }
    return copied == 0 && Path::Join(process.working_directory, path->text, path->resolved) &&
                   Path::ReplaceProcSelf(path->resolved, process.id)
               ? 0
               : User::SyscallErrorNameTooLong;
}

// Copies a Spawn environment block: strings up to the empty one that ends it.
uint64_t CopyEnvironmentFromUser(const ProcessRecord& process, uint64_t address,
                                 char (&block)[User::MaximumEnvironmentSize])
{
    const size_t copied =
        Memory::UserCopy::CopyInPrefix(CopyTarget(process), address, block, sizeof(block));
    bool after_terminator = true;
    for (size_t index = 0; index < copied; ++index)
    {
        if (block[index] == '\0' && after_terminator)
        {
            return 0;
        }
        after_terminator = block[index] == '\0';
    }
    return copied < sizeof(block) ? User::SyscallErrorBadAddress
                                  : User::SyscallErrorInvalidArgument;
}

// The first console is uid 0's. The real uid decides, not the effective one: a setuid program
// keeps its caller's, so it cannot write here for a caller who may not.
uint64_t WriteCharacterSyscall(void* context, char character)
{
    const Security::Snapshot credentials = TakeCredentials(static_cast<ProcessRecord*>(context));
    if (!credentials || credentials->real_user != 0)
    {
        return User::SyscallErrorNotPermitted;
    }
    Console::WriteCharacter(character);
    return 0;
}

uint64_t RightsSyscall(void* context)
{
    const Security::Snapshot credentials = TakeCredentials(static_cast<ProcessRecord*>(context));
    return credentials ? credentials->rights : 0;
}

uint64_t CredentialsSyscall(void* context, uint64_t buffer)
{
    auto* process = static_cast<ProcessRecord*>(context);
    if (!UserRangeWritable(*process, buffer, sizeof(User::ProcessCredentials)))
    {
        return User::SyscallErrorBadAddress;
    }
    const Security::Snapshot credentials = TakeCredentials(process);
    if (!credentials)
    {
        return User::SyscallErrorNotPermitted;
    }
    uint32_t file_mask;
    {
        Sync::SpinLockGuard guard(process_lock);
        file_mask = process->file_mask;
    }
    const User::ProcessCredentials result = Security::ToProcessCredentials(*credentials, file_mask);
    return CopyToUser(*process, buffer, &result, sizeof(result)) ? 0 : User::SyscallErrorBadAddress;
}

uint64_t RestrictSyscall(void* context, uint64_t rights)
{
    return ChangeCredentials(static_cast<ProcessRecord*>(context),
                             [rights](const Security::Credentials& current)
                             { return Security::Restrict(current, rights); });
}

// A user id is 32 bits; User::KeepId is the one that leaves an id alone.
bool IsIdArgument(uint64_t value)
{
    return value <= UINT32_MAX;
}

// The arguments of the POSIX form: SetIdsPosix and one id in `real`, 0 elsewhere.
bool PosixIdArgument(uint64_t real, uint64_t effective, uint64_t saved, uint32_t* id)
{
    const uint64_t value = real & ~User::SetIdsPosix;
    if (effective != 0 || saved != 0 || value >= User::KeepId)
    {
        return false;
    }
    *id = static_cast<uint32_t>(value);
    return true;
}

uint64_t SetUserIdsSyscall(void* context, uint64_t real, uint64_t effective, uint64_t saved)
{
    if ((real & User::SetIdsPosix) != 0)
    {
        uint32_t id;
        if (!PosixIdArgument(real, effective, saved, &id))
        {
            return User::SyscallErrorInvalidArgument;
        }
        return ChangeCredentials(static_cast<ProcessRecord*>(context),
                                 [id](const Security::Credentials& current)
                                 { return Security::SetUserId(current, id); });
    }
    if (!IsIdArgument(real) || !IsIdArgument(effective) || !IsIdArgument(saved))
    {
        return User::SyscallErrorInvalidArgument;
    }
    return ChangeCredentials(static_cast<ProcessRecord*>(context),
                             [=](const Security::Credentials& current)
                             {
                                 return Security::ChangeUserIds(current,
                                                                static_cast<uint32_t>(real),
                                                                static_cast<uint32_t>(effective),
                                                                static_cast<uint32_t>(saved));
                             });
}

uint64_t SetGroupIdsSyscall(void* context, uint64_t real, uint64_t effective, uint64_t saved)
{
    if ((real & User::SetIdsPosix) != 0)
    {
        uint32_t id;
        if (!PosixIdArgument(real, effective, saved, &id))
        {
            return User::SyscallErrorInvalidArgument;
        }
        return ChangeCredentials(static_cast<ProcessRecord*>(context),
                                 [id](const Security::Credentials& current)
                                 { return Security::SetGroupId(current, id); });
    }
    if (!IsIdArgument(real) || !IsIdArgument(effective) || !IsIdArgument(saved))
    {
        return User::SyscallErrorInvalidArgument;
    }
    return ChangeCredentials(static_cast<ProcessRecord*>(context),
                             [=](const Security::Credentials& current)
                             {
                                 return Security::ChangeGroupIds(current,
                                                                 static_cast<uint32_t>(real),
                                                                 static_cast<uint32_t>(effective),
                                                                 static_cast<uint32_t>(saved));
                             });
}

struct ReadLineText
{
    char prompt[MaximumPromptLength];
    char line[User::MaximumConsoleLineLength];
};

uint64_t ReadLineSyscall(void* context, uint64_t buffer, uint64_t capacity, uint64_t prompt)
{
    const auto* process = static_cast<const ProcessRecord*>(context);
    const Memory::HeapObject<ReadLineText> text;
    if (!text)
    {
        return User::SyscallErrorNoMemory;
    }
    const uint64_t copied =
        CopyStringFromUser(*process, prompt, text->prompt, sizeof(text->prompt));
    if (copied != 0)
    {
        return copied;
    }
    char* line = text->line;
    const size_t line_capacity =
        capacity < sizeof(text->line) ? static_cast<size_t>(capacity) : sizeof(text->line);
    if (line_capacity == 0)
    {
        return User::SyscallErrorInvalidArgument;
    }
    // Validate the destination before blocking so a bad buffer fails immediately.
    if (!UserRangeWritable(*process, buffer, line_capacity))
    {
        return User::SyscallErrorBadAddress;
    }
    const Files::Controlling controlling = ControllingTerminal(*process);
    Terminals::Terminal* const terminal = controlling.terminal;
    if (terminal == nullptr)
    {
        return User::SyscallErrorNotTerminal;
    }
    const uint64_t access = CheckBackgroundAccess(*process, terminal, User::SignalTerminalInput);
    if (access != 0)
    {
        return access;
    }
    const uint64_t length = terminal->ReadLine({OwnGroup(*process), controlling.generation},
                                               text->prompt, line, line_capacity);
    if (User::IsSyscallError(length))
    {
        return length;
    }
    if (!CopyToUser(*process, buffer, line, length + 1))
    {
        return User::SyscallErrorBadAddress;
    }
    return length;
}

struct SpawnText
{
    char line[User::MaximumCommandLineLength];
    char environment[User::MaximumEnvironmentSize];
};

uint64_t SpawnError(SpawnStatus status, const SpawnOptions* options, ProcessId child)
{
    switch (status)
    {
    case SpawnStatus::Started:
        return child;
    case SpawnStatus::NotFound:
        return User::SyscallErrorNotFound;
    case SpawnStatus::IsDirectory:
        return User::SyscallErrorIsDirectory;
    case SpawnStatus::NameTooLong:
        return User::SyscallErrorNameTooLong;
    case SpawnStatus::InvalidArguments:
        return User::SyscallErrorInvalidArgument;
    case SpawnStatus::InvalidExecutable:
        return User::SyscallErrorNotExecutable;
    case SpawnStatus::NoResources:
        return User::SyscallErrorNoMemory;
    case SpawnStatus::Busy:
        return User::SyscallErrorBusy;
    case SpawnStatus::Loop:
        return User::SyscallErrorLoop;
    case SpawnStatus::ShuttingDown:
        return User::SyscallErrorShuttingDown;
    case SpawnStatus::TooManyChildren:
        return User::SyscallErrorWouldBlock;
    case SpawnStatus::Refused:
        return options != nullptr ? options->error : User::SyscallErrorFailed;
    case SpawnStatus::AccessDenied:
        return User::SyscallErrorAccessDenied;
    default:
        return User::SyscallErrorFailed;
    }
}

// The command line and the environment are copied from the caller once each, then Spawn works on
// the copies.
uint64_t SpawnChild(const ProcessRecord& process, uint64_t command_line, uint64_t flags,
                    uint64_t environment, SpawnOptions* options)
{
    const Memory::HeapObject<SpawnText> text;
    if (!text)
    {
        return User::SyscallErrorNoMemory;
    }
    const uint64_t copied =
        CopyStringFromUser(process, command_line, text->line, sizeof(text->line));
    if (copied != 0)
    {
        return copied;
    }
    if (environment != 0)
    {
        const uint64_t environment_copied =
            CopyEnvironmentFromUser(process, environment, text->environment);
        if (environment_copied != 0)
        {
            return environment_copied;
        }
    }
    ProcessId child = 0;
    const SpawnStatus status = Spawn(text->line, environment != 0 ? text->environment : nullptr,
                                     process.id, flags, &child, options);
    return SpawnError(status, options, child);
}

uint64_t SpawnSyscall(void* context, uint64_t command_line, uint64_t flags, uint64_t environment)
{
    const auto* process = static_cast<const ProcessRecord*>(context);
    constexpr uint64_t KnownFlags =
        User::SpawnBackground | User::SpawnSessionLeader | User::SpawnSetGroup | User::SpawnTraced;
    const uint64_t low_flags = flags & ((1ULL << User::SpawnGroupShift) - 1);
    if ((low_flags & ~KnownFlags) != 0 ||
        ((low_flags & User::SpawnSetGroup) == 0 && (flags >> User::SpawnGroupShift) != 0))
    {
        return User::SyscallErrorInvalidArgument;
    }
    return SpawnChild(*process, command_line, flags, environment, nullptr);
}

struct ViewText
{
    char text[User::MaximumPathLength];
    char paths[User::MaximumViewEntries][User::MaximumPathLength];
};

// Reads and resolves the entries of a SpawnWith view as the caller, then makes the view. The first
// error ends it; with 0 the caller owns one reference to *view.
uint64_t BuildSpawnView(const ProcessRecord& process, const Security::SpawnWithRequest& request,
                        const Security::View** view)
{
    User::ViewEntry entries[User::MaximumViewEntries];
    const uint32_t count = request.view_count;
    if (!CopyFromUser(process, request.view, entries, count * sizeof(User::ViewEntry)))
    {
        return User::SyscallErrorBadAddress;
    }
    for (uint32_t index = 0; index < count; ++index)
    {
        const uint32_t access = entries[index].access;
        if (entries[index].reserved != 0 || !User::ValidViewAccess(access))
        {
            return User::SyscallErrorInvalidArgument;
        }
    }
    const Memory::HeapObject<ViewText> texts;
    if (!texts)
    {
        return User::SyscallErrorNoMemory;
    }
    const CallerView caller = TakeCaller(&process);
    if (!caller.credentials)
    {
        return User::SyscallErrorNotPermitted;
    }
    Security::ViewPath paths[User::MaximumViewEntries];
    for (uint32_t index = 0; index < count; ++index)
    {
        char* text = texts->text;
        const uint64_t copied =
            CopyStringFromUser(process, entries[index].path, text, sizeof(texts->text));
        if (copied == User::SyscallErrorBadAddress)
        {
            return copied;
        }
        if (copied != 0)
        {
            return User::SyscallErrorNameTooLong;
        }
        if (text[0] != '/')
        {
            return User::SyscallErrorInvalidArgument;
        }
        char* resolved = texts->paths[index];
        const uint64_t length =
            Files::ResolvePath(text, resolved, sizeof(texts->paths[index]), caller.Get());
        if (User::IsSyscallError(length))
        {
            return length == User::SyscallErrorRange ? User::SyscallErrorNameTooLong : length;
        }
        paths[index] = {resolved, static_cast<uint32_t>(length), entries[index].access};
    }
    *view = Security::MakeView(paths, count);
    return *view != nullptr ? 0 : User::SyscallErrorNoMemory;
}

uint64_t SpawnWithSyscall(void* context, uint64_t command_line, uint64_t request_address,
                          uint64_t environment)
{
    const auto* process = static_cast<const ProcessRecord*>(context);
    User::SpawnRequest request;
    if (!CopyFromUser(*process, request_address, &request, sizeof(request)))
    {
        return User::SyscallErrorBadAddress;
    }
    SpawnOptions options;
    const uint64_t parsed = Security::ParseSpawnRequest(request, &options.request);
    if (parsed != 0)
    {
        return parsed;
    }
    const Memory::HeapObject<UserPath> directory;
    if (options.request.set_directory)
    {
        const uint64_t copied = CopyPathFromUser(*process, request.working_directory, directory);
        if (copied != 0)
        {
            return copied;
        }
        options.directory = directory->resolved;
    }
    const Security::View* view = nullptr;
    if (options.request.choice.set_view)
    {
        const uint64_t built = BuildSpawnView(*process, options.request, &view);
        if (built != 0)
        {
            return built;
        }
        options.request.choice.view = view;
    }
    const uint64_t result =
        SpawnChild(*process, command_line, options.request.spawn_flags, environment, &options);
    Security::Release(view);
    return result;
}

struct ReportWatch
{
    const ProcessRecord* child;
    uint64_t flags;
};

bool ReportReady(const ReportWatch& watch)
{
    const Report report = watch.child->report;
    return (report == Report::Stopped && (watch.flags & User::WaitStopped) != 0) ||
           (report == Report::Continued && (watch.flags & User::WaitContinued) != 0);
}

bool ReportReadyOrInterrupted(const void* watch)
{
    return ReportReady(*static_cast<const ReportWatch*>(watch)) || CallerInterrupted();
}

// The WaitResult for a report the watch asks for, or WaitResultExited for none.
uint64_t TakeReport(ProcessRecord* child, const ReportWatch& watch, uint64_t* status)
{
    Sync::SpinLockGuard guard(process_lock);
    if (!ReportReady(watch))
    {
        return User::WaitResultExited;
    }
    const bool stopped = child->report == Report::Stopped;
    child->report = Report::None;
    *status = stopped ? static_cast<uint64_t>(child->stop_signal) : 0;
    return stopped ? User::WaitResultStopped : User::WaitResultContinued;
}

uint64_t WaitSyscall(void* context, uint64_t process_id, uint64_t status_pointer, uint64_t flags)
{
    const auto* process = static_cast<const ProcessRecord*>(context);
    if ((flags & ~(User::WaitNoHang | User::WaitStopped | User::WaitContinued)) != 0)
    {
        return User::SyscallErrorInvalidArgument;
    }
    ProcessPin pin;
    ProcessRecord* child = pin.Acquire(process_id, process->id);
    if (child == nullptr)
    {
        return User::SyscallErrorNotChild;
    }
    if (!UserRangeWritable(*process, status_pointer, sizeof(uint64_t)))
    {
        return User::SyscallErrorBadAddress;
    }
    const ReportWatch watch = {child, flags};
    for (;;)
    {
        uint64_t status = 0;
        const uint64_t report = TakeReport(child, watch, &status);
        if (report != User::WaitResultExited)
        {
            return CopyToUser(*process, status_pointer, &status, sizeof(status))
                       ? report
                       : User::SyscallErrorBadAddress;
        }
        // Another thread of the caller may have reaped the child already.
        const Scheduler::TaskState state = Scheduler::GetState(child->task);
        if (state == Scheduler::TaskState::Empty)
        {
            return User::SyscallErrorNotChild;
        }
        if ((flags & User::WaitNoHang) != 0 && state != Scheduler::TaskState::Complete)
        {
            return User::SyscallErrorWouldBlock;
        }
        if (Scheduler::Wait(child->task, nullptr, ReportReadyOrInterrupted, &watch))
        {
            break;
        }
        if (Scheduler::GetState(child->task) == Scheduler::TaskState::Empty)
        {
            return User::SyscallErrorNotChild;
        }
        // A signal ends the wait early; the child stays to be waited for again.
        if (!ReportReady(watch))
        {
            return User::SyscallErrorInterrupted;
        }
    }
    uint64_t exit_status;
    // Only one waiter reaps the child; the others find it gone.
    if (!Wait(process_id, &exit_status))
    {
        return User::SyscallErrorNotChild;
    }
    if (!CopyToUser(*process, status_pointer, &exit_status, sizeof(exit_status)))
    {
        return User::SyscallErrorBadAddress;
    }
    return User::WaitResultExited;
}

// Frees frames unmapped from program once no CPU can still reach them through its TLB.
void FreeUnmappedFrames(const UserProgram& program, const uint64_t* frames, size_t count)
{
    if (count == 0)
    {
        return;
    }
    Memory::ShootDownUserMappings(program.address_space);
    for (size_t index = 0; index < count; ++index)
    {
        Memory::FreePageFrame(frames[index]);
    }
}

// Unmaps the whole pages between the new and the old break, and frees their frames. The page
// holding the new break stays, with its old contents. Pages are unmapped under the memory lock
// and freed after it, since freeing waits for the other CPUs running the process.
uint64_t ShrinkHeap(UserProgram& program, uint64_t decrement)
{
    const uint64_t page_size = Memory::PageSize;
    // Sized from the request, before the lock: at most one frame per page it spans, plus one.
    const size_t capacity =
        static_cast<size_t>(decrement / page_size > program.page_limit ? program.page_limit
                                                                       : decrement / page_size + 1);
    auto* frames = static_cast<uint64_t*>(Memory::AllocateZeroed(capacity, sizeof(uint64_t)));
    if (frames == nullptr)
    {
        return User::SyscallErrorNoMemory;
    }
    size_t count = 0;
    uint64_t previous_break = 0;
    {
        Sync::SpinLockGuard guard(program.memory_lock);
        previous_break = program.heap_break;
        if (decrement > previous_break - program.heap_start)
        {
            Memory::Deallocate(frames);
            return User::SyscallErrorInvalidArgument;
        }
        const uint64_t new_break = previous_break - decrement;
        const uint64_t page_end = (previous_break + page_size - 1) & ~(page_size - 1);
        for (uint64_t page_address = (new_break + page_size - 1) & ~(page_size - 1);
             page_address < page_end && count < capacity; page_address += page_size)
        {
            uint64_t physical_address;
            if (Memory::UnmapUserPage(program.address_space, page_address, &physical_address))
            {
                frames[count++] = physical_address;
                Memory::UnchargePagesLocked(program, 1);
            }
        }
        program.heap_break = new_break;
    }
    FreeUnmappedFrames(program, frames, count);
    Memory::Deallocate(frames);
    return previous_break;
}

// A negative increment, as a two's-complement value, shrinks the heap.
uint64_t ExtendHeapSyscall(void* context, uint64_t increment)
{
    UserProgram& program = static_cast<ProcessRecord*>(context)->program;
    if (static_cast<int64_t>(increment) < 0)
    {
        return ShrinkHeap(program, 0 - increment);
    }
    const uint64_t start = Perf::Now();
    Sync::SpinLockGuard guard(program.memory_lock);
    const uint64_t previous_break = program.heap_break;
    // The heap may grow up to, but never into, the lowest thread stack slot's guard page or the
    // mapping window above it.
    const uint64_t stack_region_base =
        ThreadStacks::Bottom(program.layout.stack_top, UserStackRegionPages, User::MaximumThreads);
    const uint64_t heap_limit = Memory::HeapCeiling(program.heap_start, stack_region_base);
    if (previous_break > heap_limit || increment > heap_limit - previous_break)
    {
        return User::SyscallErrorInvalidArgument;
    }
    const uint64_t page_size = Memory::PageSize;
    const uint64_t new_break = previous_break + increment;
    uint64_t page_address = (previous_break + page_size - 1) & ~(page_size - 1);
    const uint64_t page_end = (new_break + page_size - 1) & ~(page_size - 1);
    // Fail before mapping anything when the page limit cannot cover the request.
    if ((page_end - page_address) / page_size > program.page_limit - program.mapped_page_count)
    {
        return User::SyscallErrorNoMemory;
    }
    const uint64_t grown_pages = (page_end - page_address) / page_size;
    for (; page_address < page_end; page_address += page_size)
    {
        // A call that ran out of physical memory part-way leaves its pages mapped above the
        // break; a later call reuses them.
        uint64_t mapped_address;
        bool writable;
        if (Memory::TranslateUserPage(program.address_space, page_address, &mapped_address,
                                      &writable))
        {
            continue;
        }
        uint64_t physical_address;
        if (!AllocateProgramPage(&program, &physical_address))
        {
            return User::SyscallErrorNoMemory;
        }
        if (!Memory::MapPage(program.address_space, page_address, physical_address,
                             Memory::PageFlags::Read | Memory::PageFlags::Write |
                                 Memory::PageFlags::User))
        {
            Memory::FreePageFrame(physical_address);
            Memory::UnchargePagesLocked(program, 1);
            return User::SyscallErrorNoMemory;
        }
    }
    program.heap_break = new_break;
    Perf::Add(Perf::Event::HeapGrow, start, grown_pages);
    return previous_break;
}

uint64_t MemoryMapSyscall(void* context, uint64_t request_address)
{
    auto* process = static_cast<ProcessRecord*>(context);
    User::MemoryMapRequest request;
    if (!CopyFromUser(*process, request_address, &request, sizeof(request)))
    {
        return User::SyscallErrorBadAddress;
    }
    constexpr uint32_t Rights = User::MemoryProtectRead | User::MemoryProtectWrite;
    const bool anonymous = request.flags == (User::MemoryMapPrivate | User::MemoryMapAnonymous);
    const bool shared = request.flags == User::MemoryMapShared;
    if (request.length == 0 || request.reserved != 0 || (request.protection & ~Rights) != 0 ||
        (request.protection & User::MemoryProtectRead) == 0 || !(anonymous || shared) ||
        (anonymous && (request.descriptor != -1 || request.offset != 0)) ||
        (shared && request.offset % Memory::PageSize != 0))
    {
        return User::SyscallErrorInvalidArgument;
    }
    const uint64_t pages =
        request.length / Memory::PageSize + (request.length % Memory::PageSize != 0 ? 1 : 0);
    const Memory::PageFlags protection = (request.protection & User::MemoryProtectWrite) != 0
                                             ? Memory::PageFlags::Read | Memory::PageFlags::Write
                                             : Memory::PageFlags::Read;
    if (anonymous)
    {
        return Memory::MapAnonymous(process->program, pages, protection);
    }
    Memory::Object* object = nullptr;
    const uint64_t found =
        request.descriptor < 0
            ? User::SyscallErrorBadDescriptor
            : Files::FindMemoryObject(&process->files, request.descriptor, &object);
    if (found != 0)
    {
        return found == User::SyscallErrorNoDevice ? User::SyscallErrorNotMappable : found;
    }
    const uint64_t result = Memory::MapObject(process->program, object,
                                              request.offset / Memory::PageSize, pages, protection);
    Memory::ReleaseObject(object);
    return result;
}

uint64_t MemoryUnmapSyscall(void* context, uint64_t address, uint64_t length)
{
    return Memory::Unmap(static_cast<ProcessRecord*>(context)->program, address, length);
}

uint64_t MemoryObjectCreateSyscall(void* context, uint64_t flags)
{
    return Files::CreateMemoryObject(&static_cast<ProcessRecord*>(context)->files, flags);
}

uint64_t TruncateSyscall(void* context, uint64_t descriptor, uint64_t length)
{
    auto* process = static_cast<ProcessRecord*>(context);
    return Files::Truncate(&process->files, descriptor, length, process->id);
}

uint64_t SleepSyscall(void*, uint64_t milliseconds)
{
    const uint64_t ticks_per_second = Time::TicksPerSecond();
    constexpr uint64_t MaximumMilliseconds = 24ULL * 60 * 60 * 1000;
    if (ticks_per_second == 0 || milliseconds > MaximumMilliseconds)
    {
        return User::SyscallErrorInvalidArgument;
    }
    // Round up so the program sleeps at least as long as it asked. A signal ends it early, and
    // other wakeups go back to sleep.
    if (milliseconds == 0)
    {
        Scheduler::Yield();
        return 0;
    }
    const uint64_t ticks = (milliseconds * ticks_per_second + 999) / 1000;
    const uint64_t deadline = Time::TickCount() + ticks;
    while (Time::TickCount() < deadline)
    {
        if (CallerInterrupted())
        {
            // After a stop, the call starts again with the time that was left.
            const uint64_t left = deadline - Time::TickCount();
            CallerContext()->restart_argument =
                (left * 1000 + ticks_per_second - 1) / ticks_per_second;
            return User::SyscallErrorInterrupted;
        }
        Scheduler::SleepUntil(deadline);
    }
    return 0;
}

uint64_t ReadClockSyscall(void*)
{
    uint64_t nanoseconds;
    return Time::ReadWallClock(&nanoseconds) ? nanoseconds : User::SyscallErrorFailed;
}

uint64_t SetClockSyscall(void*, uint64_t nanoseconds)
{
    if (!Time::SetWallClock(nanoseconds))
    {
        return User::SyscallErrorInvalidArgument;
    }
    Console::NotifyStatusChanged();
    return 0;
}

uint64_t GetRandomSyscall(void* context, uint64_t buffer, uint64_t length, uint64_t flags)
{
    auto* process = static_cast<ProcessRecord*>(context);
    if ((flags & ~(User::RandomNonBlocking | User::RandomDevice)) != 0)
    {
        return User::SyscallErrorInvalidArgument;
    }
    if (length > User::MaximumRandomRequest)
    {
        length = User::MaximumRandomRequest;
    }
    uint8_t bytes[256];
    uint64_t done = 0;
    while (done < length)
    {
        const uint64_t count = length - done < sizeof(bytes) ? length - done : sizeof(bytes);
        Random::FillMayReseed(bytes, count);
        const bool copied = CopyToUser(*process, buffer + done, bytes, count);
        for (uint8_t& byte : bytes)
        {
            byte = 0;
        }
        if (!copied)
        {
            return done != 0 ? done : User::SyscallErrorBadAddress;
        }
        done += count;
    }
    return done;
}

uint64_t ReadUptimeSyscall(void*)
{
    return Time::TicksPerSecond() == 0 ? User::SyscallErrorFailed : Time::UptimeMilliseconds();
}

uint64_t ReadMonotonicSyscall(void*)
{
    return Time::TicksPerSecond() == 0 ? User::SyscallErrorFailed : Time::MonotonicNanoseconds();
}

uint64_t CurrentCpuSyscall(void*)
{
    return Cpu::CurrentIndex();
}

// File data moves through a kernel buffer of this size, and each chunk is a separate filesystem
// call.
constexpr uint64_t FileChunkSize = 512;

// A regular file's reads and writes move in chunks this large when the heap has room: one chunk is
// one filesystem call, and the filesystem writes a whole call as a few large device commands
// rather than a read-modify-write per 512 bytes.
constexpr uint64_t BulkChunkSize = 64 * 1024;

class BulkBuffer
{
public:
    BulkBuffer(uint8_t* small, uint64_t length) : data_(small), size_(FileChunkSize)
    {
        if (length > FileChunkSize)
        {
            const uint64_t wanted = length < BulkChunkSize ? length : BulkChunkSize;
            auto* bulk = static_cast<uint8_t*>(Memory::Allocate(wanted));
            if (bulk != nullptr)
            {
                data_ = bulk;
                size_ = wanted;
                bulk_ = bulk;
            }
        }
    }
    ~BulkBuffer()
    {
        if (bulk_ != nullptr)
        {
            Memory::Deallocate(bulk_);
        }
    }
    BulkBuffer(const BulkBuffer&) = delete;
    BulkBuffer& operator=(const BulkBuffer&) = delete;
    uint8_t* Data() const
    {
        return data_;
    }
    uint64_t Size() const
    {
        return size_;
    }

private:
    uint8_t* data_;
    uint64_t size_;
    uint8_t* bulk_ = nullptr;
};

uint64_t OpenSyscall(void* context, uint64_t path, uint64_t flags, uint64_t mode)
{
    auto* process = static_cast<ProcessRecord*>(context);
    const Memory::HeapObject<UserPath> path_text;
    const uint64_t copied = CopyPathFromUser(*process, path, path_text);
    if (copied != 0)
    {
        return copied;
    }
    const CallerView caller = TakeCaller(process);
    if (!caller.credentials)
    {
        return User::SyscallErrorNotPermitted;
    }
    const uint64_t descriptor = Files::Open(&process->files, path_text->resolved, flags,
                                            caller.Get(), ControllingTerminal(*process), mode);
    if (!User::IsSyscallError(descriptor) && (flags & User::OpenNoControllingTerminal) == 0)
    {
        AcquireTerminal(process, descriptor);
    }
    return descriptor;
}

uint64_t ReadTerminal(ProcessRecord* process, const Files::TerminalUse& use, uint64_t buffer,
                      uint64_t length)
{
    Terminals::Terminal* const terminal = use.terminal;
    if (!UserRangeWritable(*process, buffer, length))
    {
        return User::SyscallErrorBadAddress;
    }
    const uint64_t access = CheckBackgroundAccess(*process, terminal, User::SignalTerminalInput);
    if (access != 0)
    {
        return access;
    }
    char bytes[FileChunkSize];
    const uint64_t count =
        terminal->Read({terminal->AccessGroup(CallerOf(*process)), use.generation}, bytes,
                       length < sizeof(bytes) ? length : sizeof(bytes));
    if (User::IsSyscallError(count))
    {
        return count;
    }
    return CopyToUser(*process, buffer, bytes, count) ? count : User::SyscallErrorBadAddress;
}

void RaisePipeSignal()
{
    Signals::Send(&CallerContext()->signals, User::SignalPipe);
}

LocalSockets::Calls::Caller LocalCaller(ProcessRecord* process,
                                        const Security::Credentials* credentials = nullptr)
{
    return {&process->files, CopyTarget(*process), process->id,           CallerInterrupted,
            RaisePipeSignal, credentials,          process->program.payer};
}

// Bind, Connect and Listen judge and copy the caller's credentials as of one snapshot, held until
// the call returns.
template <typename Call> uint64_t WithCredentials(ProcessRecord* process, Call call)
{
    const Security::Snapshot credentials = TakeCredentials(process);
    if (!credentials)
    {
        return User::SyscallErrorNotPermitted;
    }
    return call(LocalCaller(process, credentials.Get()));
}

bool IsLocalSocket(ProcessRecord* process, uint64_t descriptor)
{
    return Files::KindOf(&process->files, descriptor) == Files::Kind::LocalSocket;
}

// A datagram goes out whole; a stream is sent piece by piece.
uint64_t SendSocketData(ProcessRecord* process, Network::Sockets::Socket* socket, uint64_t buffer,
                        uint64_t length, const Network::Sockets::Endpoint* destination,
                        bool raise_pipe_signal, bool nonblocking)
{
    if (!Network::Sockets::IsStream(socket) && length > Network::Sockets::MaximumDatagramSize)
    {
        return User::SyscallErrorMessageTooLong;
    }
    if (!UserRangeReadable(*process, buffer, length))
    {
        return User::SyscallErrorBadAddress;
    }
    uint8_t data[Network::Sockets::MaximumDatagramSize];
    uint64_t total = 0;
    // Runs once for an empty message, which a datagram socket still sends.
    do
    {
        const uint64_t wanted = length - total < sizeof(data) ? length - total : sizeof(data);
        if (!CopyFromUser(*process, buffer + total, data, wanted))
        {
            return User::SyscallErrorBadAddress;
        }
        const uint64_t sent = Network::Sockets::SendTo(socket, data, wanted, destination,
                                                       CallerInterrupted, nonblocking);
        // As with pipes, a connection that can no longer send raises SIGPIPE.
        if (sent == User::SyscallErrorBrokenPipe && raise_pipe_signal)
        {
            Signals::Send(&CallerContext()->signals, User::SignalPipe);
        }
        if (User::IsSyscallError(sent))
        {
            return total > 0 ? total : sent;
        }
        total += sent;
        if (sent < wanted)
        {
            break;
        }
    } while (total < length);
    return total;
}

// address, if not 0, receives the sender as a User::SocketAddress.
uint64_t ReceiveSocketData(ProcessRecord* process, Network::Sockets::Socket* socket,
                           uint64_t buffer, uint64_t length, uint64_t address, bool nonblocking)
{
    // Checking both ranges first keeps a bad buffer from consuming a datagram.
    const uint64_t capacity = length < Network::Sockets::MaximumDatagramSize
                                  ? length
                                  : Network::Sockets::MaximumDatagramSize;
    if (!UserRangeWritable(*process, buffer, capacity) ||
        (address != 0 && !UserRangeWritable(*process, address, sizeof(User::SocketAddress))))
    {
        return User::SyscallErrorBadAddress;
    }
    uint8_t data[Network::Sockets::MaximumDatagramSize];
    Network::Sockets::Endpoint source = {};
    const uint64_t count = Network::Sockets::ReceiveFrom(socket, data, capacity, &source,
                                                         CallerInterrupted, nonblocking);
    if (User::IsSyscallError(count))
    {
        return count;
    }
    const User::SocketAddress sender = Network::Sockets::ToUserAddress(source);
    if (!CopyToUser(*process, buffer, data, count) ||
        (address != 0 && !CopyToUser(*process, address, &sender, sizeof(sender))))
    {
        return User::SyscallErrorBadAddress;
    }
    return count;
}

// Keeps a framebuffer file open for the length of a call, so a racing close in another thread
// cannot free what the call owns.
class FramebufferHold
{
public:
    FramebufferHold() = default;
    ~FramebufferHold()
    {
        if (owner != nullptr)
        {
            Files::DropFramebuffer(owner);
        }
    }
    FramebufferHold(const FramebufferHold&) = delete;
    FramebufferHold& operator=(const FramebufferHold&) = delete;

    const void* owner = nullptr;
};

// Whole events only: a read that finds none waits for one, unless the file is O_NONBLOCK.
uint64_t ReadFramebufferEvents(ProcessRecord* process, uint64_t descriptor, uint64_t buffer,
                               uint64_t length)
{
    FramebufferHold hold;
    bool nonblocking = false;
    const uint64_t held =
        Files::HoldFramebuffer(&process->files, descriptor, &hold.owner, &nonblocking);
    if (held != 0)
    {
        return held;
    }
    if (!Console::OwnsDisplay(hold.owner))
    {
        return User::SyscallErrorInvalidArgument;
    }
    constexpr uint64_t EventSize = sizeof(User::FramebufferEvent);
    if (length == 0)
    {
        return 0;
    }
    if (length < EventSize)
    {
        return User::SyscallErrorInvalidArgument;
    }
    const uint64_t wanted = length / EventSize < User::FramebufferEventCapacity
                                ? length / EventSize
                                : User::FramebufferEventCapacity;
    if (!UserRangeWritable(*process, buffer, wanted * EventSize))
    {
        return User::SyscallErrorBadAddress;
    }
    User::FramebufferEvent events[User::FramebufferEventCapacity];
    for (;;)
    {
        const uint64_t taken =
            Console::TakeEvents(hold.owner, events, static_cast<uint32_t>(wanted));
        if (User::IsSyscallError(taken))
        {
            return taken;
        }
        if (taken != 0)
        {
            return CopyToUser(*process, buffer, events, taken * EventSize)
                       ? taken * EventSize
                       : User::SyscallErrorBadAddress;
        }
        if (nonblocking)
        {
            return User::SyscallErrorWouldBlock;
        }
        if (CallerInterrupted())
        {
            return User::SyscallErrorInterrupted;
        }
        Console::WaitForEvents(hold.owner);
    }
}

int16_t FramebufferPollEvents(ProcessRecord* process, uint64_t descriptor)
{
    FramebufferHold hold;
    if (Files::HoldFramebuffer(&process->files, descriptor, &hold.owner) != 0)
    {
        return User::PollInvalid;
    }
    return Console::PollEvents(hold.owner);
}

uint64_t ReadSyscall(void* context, uint64_t descriptor, uint64_t buffer, uint64_t length)
{
    auto* process = static_cast<ProcessRecord*>(context);
    uint8_t chunk[FileChunkSize];
    const Files::Kind kind = Files::KindOf(&process->files, descriptor);
    if (kind == Files::Kind::None)
    {
        return User::SyscallErrorBadDescriptor;
    }
    if (kind == Files::Kind::Memory)
    {
        return User::SyscallErrorInvalidArgument;
    }
    if (kind == Files::Kind::Framebuffer)
    {
        return ReadFramebufferEvents(process, descriptor, buffer, length);
    }
    if (kind == Files::Kind::Terminal)
    {
        Files::TerminalUse use;
        Files::FileHold hold;
        const uint64_t found = Files::FindTerminal(&process->files, descriptor, &use, &hold);
        if (found != 0)
        {
            return found;
        }
        return length == 0 ? 0 : ReadTerminal(process, use, buffer, length);
    }
    if (kind == Files::Kind::LocalSocket)
    {
        return LocalSockets::Calls::Read(LocalCaller(process), descriptor, buffer, length);
    }
    if (kind == Files::Kind::Socket)
    {
        Files::FileHold hold;
        bool nonblocking = false;
        const uint64_t found = Files::FindSocket(&process->files, descriptor, &hold, &nonblocking);
        return User::IsSyscallError(found)
                   ? found
                   : ReceiveSocketData(process, hold.Socket(), buffer, length, 0, nonblocking);
    }
    // One chunk at most, since a pipe read returns as soon as any data is there.
    if (kind == Files::Kind::Pipe || kind == Files::Kind::PseudoTerminalMaster ||
        kind == Files::Kind::PointerEvents)
    {
        if (!UserRangeWritable(*process, buffer, length))
        {
            return User::SyscallErrorBadAddress;
        }
        const uint64_t wanted = length < FileChunkSize ? length : FileChunkSize;
        const uint64_t count =
            Files::Read(&process->files, descriptor, chunk, wanted, CallerInterrupted);
        if (User::IsSyscallError(count))
        {
            return count;
        }
        return CopyToUser(*process, buffer, chunk, count) ? count : User::SyscallErrorBadAddress;
    }
    if (length == 0)
    {
        return Files::Read(&process->files, descriptor, nullptr, 0);
    }
    // Checking the whole range first keeps a bad buffer from consuming file data.
    if (!UserRangeWritable(*process, buffer, length))
    {
        return User::SyscallErrorBadAddress;
    }
    const BulkBuffer staging(chunk, kind == Files::Kind::File ? length : 0);
    uint64_t total = 0;
    while (total < length)
    {
        const uint64_t wanted = length - total < staging.Size() ? length - total : staging.Size();
        const uint64_t count = Files::Read(&process->files, descriptor, staging.Data(), wanted);
        if (User::IsSyscallError(count))
        {
            return total > 0 ? total : count;
        }
        if (!CopyToUser(*process, buffer + total, staging.Data(), count))
        {
            return User::SyscallErrorBadAddress;
        }
        total += count;
        if (count < wanted)
        {
            break;
        }
    }
    return total;
}

uint64_t WriteSyscall(void* context, uint64_t descriptor, uint64_t buffer, uint64_t length)
{
    auto* process = static_cast<ProcessRecord*>(context);
    uint8_t chunk[FileChunkSize];
    const Files::Kind kind = Files::KindOf(&process->files, descriptor);
    if (kind == Files::Kind::None)
    {
        return User::SyscallErrorBadDescriptor;
    }
    if (kind == Files::Kind::Framebuffer || kind == Files::Kind::Memory)
    {
        return User::SyscallErrorInvalidArgument;
    }
    if (kind == Files::Kind::LocalSocket)
    {
        return LocalSockets::Calls::Write(LocalCaller(process), descriptor, buffer, length);
    }
    if (kind == Files::Kind::Socket)
    {
        Files::FileHold hold;
        bool nonblocking = false;
        const uint64_t found = Files::FindSocket(&process->files, descriptor, &hold, &nonblocking);
        return User::IsSyscallError(found) ? found
                                           : SendSocketData(process, hold.Socket(), buffer, length,
                                                            nullptr, true, nonblocking);
    }
    Files::TerminalUse use = {};
    Files::FileHold terminal_hold;
    if (kind == Files::Kind::Terminal)
    {
        const uint64_t found =
            Files::FindTerminal(&process->files, descriptor, &use, &terminal_hold);
        if (found != 0)
        {
            return found;
        }
    }
    Terminals::Terminal* const terminal = use.terminal;
    if (length == 0)
    {
        return terminal != nullptr ? 0 : Files::Write(&process->files, descriptor, nullptr, 0);
    }
    if (!UserRangeReadable(*process, buffer, length))
    {
        return User::SyscallErrorBadAddress;
    }
    const BulkBuffer staging(chunk, kind == Files::Kind::File ? length : 0);
    uint64_t total = 0;
    while (total < length)
    {
        const uint64_t wanted = length - total < staging.Size() ? length - total : staging.Size();
        if (!CopyFromUser(*process, buffer + total, staging.Data(), wanted))
        {
            return User::SyscallErrorBadAddress;
        }
        if (terminal != nullptr)
        {
            const uint64_t written = terminal->Write(reinterpret_cast<const char*>(staging.Data()),
                                                     wanted, use.generation);
            if (User::IsSyscallError(written))
            {
                return total > 0 ? total : written;
            }
            total += written;
            if (written < wanted)
            {
                break;
            }
            continue;
        }
        const uint64_t count =
            Files::Write(&process->files, descriptor, staging.Data(), wanted, CallerInterrupted);
        // As on Unix, writing to a pipe nobody reads also raises SIGPIPE, which ends the writer
        // unless it handles or ignores it.
        if (count == User::SyscallErrorBrokenPipe)
        {
            Signals::Send(&CallerContext()->signals, User::SignalPipe);
        }
        if (User::IsSyscallError(count))
        {
            return total > 0 ? total : count;
        }
        total += count;
        if (count < wanted)
        {
            break;
        }
    }
    return total;
}

uint64_t CloseSyscall(void* context, uint64_t descriptor)
{
    return Files::Close(&static_cast<ProcessRecord*>(context)->files, descriptor);
}

uint64_t SeekSyscall(void* context, uint64_t descriptor, uint64_t offset, uint64_t whence)
{
    return Files::Seek(&static_cast<ProcessRecord*>(context)->files, descriptor, offset, whence);
}

uint64_t DuplicateSyscall(void* context, uint64_t descriptor, uint64_t target, uint64_t flags)
{
    return Files::Duplicate(&static_cast<ProcessRecord*>(context)->files, descriptor, target,
                            flags);
}

uint64_t ProcessGroupSyscall(void* context, uint64_t process_id)
{
    const auto* caller = static_cast<const ProcessRecord*>(context);
    Sync::SpinLockGuard guard(process_lock);
    const ProcessRecord* target = process_id == 0 ? caller : FindProcessLocked(process_id);
    return target == nullptr ? User::SyscallErrorNotFound : target->group;
}

uint64_t ForegroundGroupSyscall(void* context, uint64_t descriptor, uint64_t set, uint64_t group)
{
    auto* caller = static_cast<ProcessRecord*>(context);
    Files::TerminalUse use;
    const uint64_t found = Files::FindTerminal(&caller->files, descriptor, &use);
    if (found == User::SyscallErrorNotTerminal && set == 0)
    {
        // As Linux: a pty master tells the slave's foreground group, so that the program on the
        // master's side can tell a shell at its prompt from a job.
        PseudoTerminals::Pair* pair;
        if (Files::FindPseudoTerminal(&caller->files, descriptor, &pair) == 0)
        {
            return PseudoTerminals::TerminalOf(pair)->ForegroundGroup();
        }
    }
    if (found != 0)
    {
        return found;
    }
    Terminals::Terminal* const terminal = use.terminal;
    if (terminal->Stale(use.generation))
    {
        return User::SyscallErrorInputOutput;
    }
    if (set != 0)
    {
        const uint64_t access =
            CheckBackgroundAccess(*caller, terminal, User::SignalTerminalOutput);
        if (access != 0)
        {
            return access;
        }
    }
    const Terminals::Caller who = CallerOf(*caller);
    {
        Sync::SpinLockGuard guard(process_lock);
        if (set == 0)
        {
            return terminal->ForegroundGroupFor(who);
        }
        const uint64_t changed = terminal->ChangeForegroundGroup(
            who, group, GroupInSessionLocked(caller->session, group), use.generation);
        if (changed != 0)
        {
            return changed;
        }
    }
    Console::NotifyStatusChanged();
    return group;
}

// As setsid(2): fails for a group leader, whose group would then span two sessions.
uint64_t CreateSessionSyscall(void* context)
{
    auto* caller = static_cast<ProcessRecord*>(context);
    Sync::SpinLockGuard guard(process_lock);
    if (caller->group == caller->id)
    {
        return User::SyscallErrorNotPermitted;
    }
    caller->session = caller->id;
    caller->group = caller->id;
    caller->terminal = nullptr;
    return caller->id;
}

uint64_t SessionIdSyscall(void* context, uint64_t process_id)
{
    const auto* caller = static_cast<const ProcessRecord*>(context);
    Sync::SpinLockGuard guard(process_lock);
    const ProcessRecord* target = process_id == 0 ? caller : FindProcessLocked(process_id);
    return target == nullptr ? User::SyscallErrorNotFound : target->session;
}

// target as kill(2): a process ID, 0 for the caller's group, -1 for every process but init and
// the caller, or -group. Signal 0 only checks that the target exists and may be signaled. The
// rule is Security::MaySignal (5.6); a target that only holds refused ones is EPERM.
// The context of a thread of the process: 0 or 1 is the main one.
UserExecutionContext* TraceContextLocked(ProcessRecord* process, uint32_t thread)
    REQUIRES(process_lock)
{
    if (thread <= 1)
    {
        return &process->program.execution_context;
    }
    for (ThreadRecord& candidate : process->threads)
    {
        if (candidate.id == thread)
        {
            return &candidate.context;
        }
    }
    return nullptr;
}

// The one profile the kernel holds (TraceRequest::ProfileStart): a ring the timer-tick sampler
// fills. A record is valid while its sequence matches its slot; the writer clears the sequence
// before it fills the record and sets it last, and a reader compares it before and after the copy.
constexpr uint64_t ProfileRingSize = 4096;
std::atomic<ProcessId> profile_target{0};
std::atomic<ProcessId> profile_owner{0};
std::atomic<uint64_t> profile_head{0};
User::ProfileRecord profile_ring[ProfileRingSize];

// Called with the memory lock held, which the analysis cannot follow from SampleUser's TryLock.
bool ReadUserWordsLocked(UserProgram* program, uint64_t address,
                         uint64_t* words) NO_THREAD_SAFETY_ANALYSIS
{
    if ((address & 7) != 0 || (address & (Memory::PageSize - 1)) > Memory::PageSize - 16 ||
        address >= 0x0000800000000000ull)
    {
        return false;
    }
    uint64_t physical_address;
    bool writable;
    if (!Memory::TranslateUserPage(program->address_space, address & ~(Memory::PageSize - 1),
                                   &physical_address, &writable))
    {
        return false;
    }
    volatile uint8_t* bytes = PhysicalBytes(physical_address) + (address & (Memory::PageSize - 1));
    words[0] = *reinterpret_cast<volatile uint64_t*>(bytes);
    words[1] = *reinterpret_cast<volatile uint64_t*>(bytes + 8);
    return true;
}

uint64_t ProfileRequest(ProcessRecord* caller, User::TraceRequest request, uint64_t process_id,
                        uint64_t block_address, User::TraceBlock block)
{
    if (request == User::TraceRequest::ProfileStart)
    {
        ProcessPin pin;
        ProcessRecord* child = pin.Acquire(process_id);
        if (child == nullptr || child == caller)
        {
            return User::SyscallErrorNotChild;
        }
        const Security::Snapshot mine = TakeCredentials(caller);
        if (!mine)
        {
            return User::SyscallErrorNotPermitted;
        }
        Sync::SpinLockGuard guard(process_lock);
        const Security::Credentials* theirs = child->credentials.Peek();
        if (theirs == nullptr)
        {
            return User::SyscallErrorNotPermitted;
        }
        const uint64_t allowed = Security::MayTrace(
            {caller->id, mine->user, mine->rights},
            {child->id, child->parent, child->parent == 0, theirs->real_user, theirs->user,
             theirs->saved_user, theirs->rights, DescendsFromLocked(caller, child->id)});
        if (allowed != 0)
        {
            return allowed;
        }
        ProcessId expected = 0;
        if (!profile_owner.compare_exchange_strong(expected, caller->id))
        {
            return User::SyscallErrorBusy;
        }
        for (User::ProfileRecord& record : profile_ring)
        {
            __atomic_store_n(&record.sequence, 0, __ATOMIC_RELAXED);
        }
        profile_head.store(0, std::memory_order_relaxed);
        profile_target.store(child->id, std::memory_order_release);
        return UserImageBase(&child->program.execution_context);
    }
    if (profile_owner.load(std::memory_order_acquire) != caller->id)
    {
        return User::SyscallErrorNotPermitted;
    }
    if (request == User::TraceRequest::ProfileStop)
    {
        profile_target.store(0, std::memory_order_release);
        profile_owner.store(0, std::memory_order_release);
        return 0;
    }
    if (block.length < sizeof(User::ProfileRecord) || block.length > User::MaximumProfileTransfer)
    {
        return User::SyscallErrorInvalidArgument;
    }
    const uint64_t head = profile_head.load(std::memory_order_acquire);
    uint64_t sequence = block.address < 1 ? 1 : block.address;
    if (head > ProfileRingSize && sequence <= head - ProfileRingSize)
    {
        sequence = head - ProfileRingSize + 1;
    }
    const uint64_t room = block.length / sizeof(User::ProfileRecord);
    uint64_t count = 0;
    for (; sequence <= head && count < room; ++sequence)
    {
        User::ProfileRecord copy;
        const User::ProfileRecord& slot = profile_ring[(sequence - 1) % ProfileRingSize];
        if (__atomic_load_n(&slot.sequence, __ATOMIC_ACQUIRE) != sequence)
        {
            break;
        }
        memcpy(&copy, const_cast<const User::ProfileRecord*>(&slot), sizeof(copy));
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (__atomic_load_n(&slot.sequence, __ATOMIC_RELAXED) != sequence)
        {
            break;
        }
        if (!CopyToUser(*caller, block.buffer + count * sizeof(copy), &copy, sizeof(copy)))
        {
            return User::SyscallErrorBadAddress;
        }
        ++count;
    }
    block.value = sequence;
    return CopyToUser(*caller, block_address, &block, sizeof(block)) ? count
                                                                     : User::SyscallErrorBadAddress;
}

uint64_t TraceAttach(ProcessRecord* caller, ProcessRecord* child)
{
    // Declared before the lock: the last release may free, which no spinlock may hold (I19).
    const Security::Snapshot mine = TakeCredentials(caller);
    if (!mine)
    {
        return User::SyscallErrorNotPermitted;
    }
    Sync::SpinLockGuard guard(process_lock);
    const Security::Credentials* theirs = child->credentials.Peek();
    if (theirs == nullptr)
    {
        return User::SyscallErrorNotPermitted;
    }
    const uint64_t allowed = Security::MayTrace(
        {caller->id, mine->user, mine->rights},
        {child->id, child->parent, child->parent == 0, theirs->real_user, theirs->user,
         theirs->saved_user, theirs->rights, DescendsFromLocked(caller, child->id)});
    if (allowed != 0)
    {
        return allowed;
    }
    if (child->tracer != 0)
    {
        return User::SyscallErrorBusy;
    }
    child->tracer = caller->id;
    if (child->stopped)
    {
        ReportToParentLocked(child, Report::Stopped);
    }
    else
    {
        SendSignalLocked(child, User::SignalStop);
    }
    return 0;
}

uint64_t TraceResume(const ProcessRecord* caller, ProcessRecord* child, bool detach,
                     uint64_t signal, bool step = false, uint32_t thread = 0,
                     bool only_thread = false)
{
    if (!detach && signal != 0 && !Signals::IsValid(static_cast<int>(signal)))
    {
        return User::SyscallErrorInvalidArgument;
    }
    Sync::SpinLockGuard guard(process_lock);
    if (child->tracer != caller->id)
    {
        return User::SyscallErrorNotPermitted;
    }
    if (!detach && !child->stopped)
    {
        return User::SyscallErrorWouldBlock;
    }
    UserExecutionContext* selected = TraceContextLocked(child, thread);
    if ((step || only_thread) && selected == nullptr)
    {
        return User::SyscallErrorInvalidArgument;
    }
    if (step)
    {
        UserExecutionContext* context = selected;
        if (context->trace_frame == nullptr)
        {
            return User::SyscallErrorBusy;
        }
        Arch::Trace::SetStep(context->trace_frame, true);
        context->trace_step = true;
    }
    if (detach)
    {
        child->tracer = 0;
    }
    if (child->stopped)
    {
        SetStoppedLocked(child, false);
        if (only_thread && !detach)
        {
            if (selected != &child->program.execution_context)
            {
                child->program.execution_context.stopped = true;
            }
            for (ThreadRecord& other : child->threads)
            {
                if (other.id != 0 && &other.context != selected)
                {
                    other.context.stopped = true;
                }
            }
        }
        Scheduler::WakeAll(child->resumed);
    }
    if (signal != 0)
    {
        SendSignalLocked(child, static_cast<int>(signal));
    }
    return 0;
}

uint64_t TraceThreadsRequest(ProcessRecord* caller, ProcessRecord* child,
                             const User::TraceBlock& block)
{
    constexpr uint32_t Capacity = User::MaximumThreads;
    uint32_t ids[Capacity];
    uint32_t count = 0;
    {
        Sync::SpinLockGuard guard(process_lock);
        if (child->tracer != caller->id)
        {
            return User::SyscallErrorNotPermitted;
        }
        if (child->task != 0 && Scheduler::GetState(child->task) != Scheduler::TaskState::Complete)
        {
            ids[count++] = 1;
        }
        for (const ThreadRecord& thread : child->threads)
        {
            if (thread.id != 0 && thread.task != 0 &&
                Scheduler::GetState(thread.task) != Scheduler::TaskState::Complete)
            {
                ids[count++] = static_cast<uint32_t>(thread.id);
            }
        }
    }
    const uint32_t fit = block.length < count ? static_cast<uint32_t>(block.length) : count;
    if (fit != 0 && !CopyToUser(*caller, block.buffer, ids, fit * sizeof(ids[0])))
    {
        return User::SyscallErrorBadAddress;
    }
    return count;
}

uint64_t TraceStatusRequest(ProcessRecord* caller, ProcessRecord* child, uint64_t block_address,
                            User::TraceBlock block)
{
    uint64_t state = User::TraceRunning;
    {
        Sync::SpinLockGuard guard(process_lock);
        if (child->tracer != caller->id)
        {
            return User::SyscallErrorNotPermitted;
        }
        if (child->exiting || (child->task != 0 &&
                               Scheduler::GetState(child->task) == Scheduler::TaskState::Complete))
        {
            state = User::TraceGone;
            block.value = child->exit_status;
        }
        else if (child->stopped)
        {
            state = User::TraceStopped;
            block.value = static_cast<uint64_t>(child->stop_signal);
            block.thread = child->stop_signal == User::SignalTrap && child->stop_thread != 0
                               ? child->stop_thread
                               : 1;
        }
    }
    return CopyToUser(*caller, block_address, &block, sizeof(block)) ? state
                                                                     : User::SyscallErrorBadAddress;
}

// The registers exist while the thread holds on its way back to user mode, which can lag the
// stop by a tick.
uint64_t TraceRegistersRequest(ProcessRecord* caller, ProcessRecord* child, bool write,
                               const User::TraceBlock& block)
{
    User::TraceRegisters registers = {};
    if (write ? !CopyFromUser(*caller, block.buffer, &registers, sizeof(registers))
              : !UserRangeWritable(*caller, block.buffer, sizeof(registers)))
    {
        return User::SyscallErrorBadAddress;
    }
    const uint64_t deadline = Time::TickCount() + static_cast<uint64_t>(Time::TicksPerSecond());
    for (;;)
    {
        {
            Sync::SpinLockGuard guard(process_lock);
            UserExecutionContext* context = TraceContextLocked(child, block.thread);
            if (child->tracer != caller->id)
            {
                return User::SyscallErrorNotPermitted;
            }
            if (context == nullptr)
            {
                return User::SyscallErrorInvalidArgument;
            }
            if (!child->stopped)
            {
                return User::SyscallErrorWouldBlock;
            }
            if (!context->active)
            {
                return User::SyscallErrorBusy;
            }
            if (context->trace_frame != nullptr)
            {
                if (write)
                {
                    return Arch::Trace::Apply(context->trace_frame, registers)
                               ? 0
                               : User::SyscallErrorInvalidArgument;
                }
                Arch::Trace::Capture(context->trace_frame, &registers);
                break;
            }
        }
        if (Time::TickCount() >= deadline)
        {
            return User::SyscallErrorTimedOut;
        }
        Scheduler::SleepUntil(Time::TickCount() + 1);
    }
    return CopyToUser(*caller, block.buffer, &registers, sizeof(registers))
               ? 0
               : User::SyscallErrorBadAddress;
}

uint64_t TraceImageBase(const ProcessRecord* caller, const ProcessRecord* child)
{
    {
        Sync::SpinLockGuard guard(process_lock);
        if (child->tracer != caller->id)
        {
            return User::SyscallErrorNotPermitted;
        }
    }
    return UserImageBase(&child->program.execution_context);
}

uint64_t TraceMemoryRequest(ProcessRecord* caller, ProcessRecord* child, bool write,
                            const User::TraceBlock& block)
{
    constexpr size_t Chunk = 512;
    const bool force = write && (block.value & User::TraceForce) != 0;
    if (block.length == 0 || block.length > User::MaximumTraceTransfer)
    {
        return User::SyscallErrorInvalidArgument;
    }
    if (block.address > UINT64_MAX - block.length || block.buffer > UINT64_MAX - block.length)
    {
        return User::SyscallErrorBadAddress;
    }
    {
        Sync::SpinLockGuard guard(process_lock);
        if (child->tracer != caller->id)
        {
            return User::SyscallErrorNotPermitted;
        }
        if (!child->stopped)
        {
            return User::SyscallErrorWouldBlock;
        }
    }
    uint8_t bytes[Chunk];
    for (uint64_t done = 0; done < block.length; done += Chunk)
    {
        const size_t count =
            static_cast<size_t>(block.length - done < Chunk ? block.length - done : Chunk);
        // A forced write reaches read-only pages, for a breakpoint in text; every page of a
        // program is a private frame, filled from its ELF on first touch.
        const bool copied =
            write ? CopyFromUser(*caller, block.buffer + done, bytes, count) &&
                        (force ? Memory::UserCopy::CopyOut(ForcedCopyTarget(*child),
                                                           block.address + done, bytes, count)
                               : CopyToUser(*child, block.address + done, bytes, count))
                  : CopyFromUser(*child, block.address + done, bytes, count) &&
                        CopyToUser(*caller, block.buffer + done, bytes, count);
        if (!copied)
        {
            return User::SyscallErrorBadAddress;
        }
    }
    return 0;
}

uint64_t TraceSyscall(void* context, uint64_t request, uint64_t process_id, uint64_t block_address)
{
    auto* caller = static_cast<ProcessRecord*>(context);
    User::TraceBlock block;
    if (!CopyFromUser(*caller, block_address, &block, sizeof(block)))
    {
        return User::SyscallErrorBadAddress;
    }
    if (block.reserved != 0)
    {
        return User::SyscallErrorInvalidArgument;
    }
    const auto kind = static_cast<User::TraceRequest>(request);
    if (kind == User::TraceRequest::ProfileStart || kind == User::TraceRequest::ProfileStop ||
        kind == User::TraceRequest::ProfileRead)
    {
        return ProfileRequest(caller, kind, process_id, block_address, block);
    }
    ProcessPin pin;
    ProcessRecord* child = pin.Acquire(process_id);
    if (child == nullptr || child == caller)
    {
        return User::SyscallErrorNotChild;
    }
    switch (kind)
    {
    case User::TraceRequest::Attach:
        return TraceAttach(caller, child);
    case User::TraceRequest::Detach:
        return TraceResume(caller, child, true, 0);
    case User::TraceRequest::Continue:
        return TraceResume(caller, child, false, block.value, false, block.thread,
                           (block.address & User::TraceOnlyThread) != 0);
    case User::TraceRequest::Step:
        return TraceResume(caller, child, false, block.value, true, block.thread,
                           (block.address & User::TraceOnlyThread) != 0);
    case User::TraceRequest::Threads:
        return TraceThreadsRequest(caller, child, block);
    case User::TraceRequest::Status:
        return TraceStatusRequest(caller, child, block_address, block);
    case User::TraceRequest::ImageBase:
        return TraceImageBase(caller, child);
    case User::TraceRequest::GetRegisters:
        return TraceRegistersRequest(caller, child, false, block);
    case User::TraceRequest::SetRegisters:
        return TraceRegistersRequest(caller, child, true, block);
    case User::TraceRequest::ReadMemory:
        return TraceMemoryRequest(caller, child, false, block);
    case User::TraceRequest::WriteMemory:
        return TraceMemoryRequest(caller, child, true, block);
    case User::TraceRequest::ProfileStart:
    case User::TraceRequest::ProfileStop:
    case User::TraceRequest::ProfileRead:
        break;
    }
    return User::SyscallErrorInvalidArgument;
}

uint64_t KillSyscall(void* context, uint64_t target, uint64_t signal)
{
    auto* caller = static_cast<ProcessRecord*>(context);
    const auto signal_number = static_cast<int>(signal);
    if (signal > static_cast<uint64_t>(User::SignalCount) ||
        (signal != 0 && !Signals::IsValid(signal_number)))
    {
        return User::SyscallErrorInvalidArgument;
    }
    // Declared before the lock: the last release may free, which no spinlock may hold (I19).
    const Security::Snapshot credentials = TakeCredentials(caller);
    if (!credentials)
    {
        return User::SyscallErrorNotPermitted;
    }
    const auto requested = static_cast<int64_t>(target);
    Sync::SpinLockGuard guard(process_lock);
    const Security::SignalSender sender{caller->id, credentials->user, credentials->rights,
                                        caller->group, caller->session};
    bool found = false;
    bool refused = false;
    for (ProcessRecord* candidate = process_list; candidate != nullptr; candidate = candidate->next)
    {
        const bool matches = requested > 0    ? candidate->id == static_cast<ProcessId>(requested)
                             : requested == 0 ? candidate->group == caller->group
                             : requested == -1
                                 ? candidate != caller
                                 : candidate->group == static_cast<ProcessId>(-requested);
        if (!matches)
        {
            continue;
        }
        if (candidate->parent == 0)
        {
            if (requested > 0)
            {
                return User::SyscallErrorNotPermitted;
            }
            continue;
        }
        const Security::Credentials* theirs = candidate->credentials.Peek();
        const uint32_t owner = theirs == nullptr ? 0
                                                 : Security::Owner(theirs->real_user, theirs->user,
                                                                   theirs->saved_user);
        const Security::SignalTarget goal{candidate->id, candidate->parent == 0, owner,
                                          candidate->group, candidate->session};
        if (!Security::MaySignal(sender, goal, DescendsFromLocked(candidate, caller->id),
                                 signal_number))
        {
            refused = true;
            continue;
        }
        found = true;
        if (signal != 0)
        {
            SendSignalLocked(candidate, signal_number);
        }
    }
    if (found)
    {
        return 0;
    }
    return refused ? User::SyscallErrorNotPermitted : User::SyscallErrorNotFound;
}

uint64_t SignalActionSyscall(void* context, uint64_t signal, uint64_t new_action,
                             uint64_t old_action)
{
    auto* process = static_cast<ProcessRecord*>(context);
    User::SignalAction requested;
    User::SignalAction previous;
    if (new_action != 0 && !CopyFromUser(*process, new_action, &requested, sizeof(requested)))
    {
        return User::SyscallErrorBadAddress;
    }
    if (old_action != 0 && !UserRangeWritable(*process, old_action, sizeof(previous)))
    {
        return User::SyscallErrorBadAddress;
    }
    const int number = static_cast<int>(signal > INT32_MAX ? 0 : signal);
    const uint64_t result = Signals::SetAction(&CallerContext()->signals, number,
                                               new_action != 0 ? &requested : nullptr, &previous);
    // Actions belong to the process, so every thread's copy changes with the caller's.
    if (result == 0 && new_action != 0)
    {
        Sync::SpinLockGuard guard(process_lock);
        Signals::SetAction(&process->program.execution_context.signals, number, &requested,
                           nullptr);
        for (ThreadRecord& thread : process->threads)
        {
            if (thread.id != 0)
            {
                Signals::SetAction(&thread.context.signals, number, &requested, nullptr);
            }
        }
    }
    if (result == 0 && old_action != 0 &&
        !CopyToUser(*process, old_action, &previous, sizeof(previous)))
    {
        return User::SyscallErrorBadAddress;
    }
    return result;
}

// Each thread has its own mask.
uint64_t SignalMaskSyscall(void*, uint64_t how, uint64_t set)
{
    return Signals::ChangeMask(&CallerContext()->signals, how, set);
}

// Ends the process for exit, a fault or a terminating signal in any thread: the first status
// wins, and every other thread gets SIGKILL.
void ExitProcess(ProcessRecord* process, uint64_t status)
{
    Sync::SpinLockGuard guard(process_lock);
    if (process->exiting)
    {
        return;
    }
    process->exiting = true;
    process->exit_status = status;
    SendSignalLocked(process, User::SignalKill);
}

void RunInUserMode(UserProgram* program, uint64_t entry, uint64_t stack_pointer, uint64_t argument,
                   UserExecutionContext* context)
{
    if (!Memory::ActivateAddressSpace(program->address_space))
    {
        context->exit_status = User::ExitStatusFault;
        context->thread_exit_only = false;
        Memory::ActivateKernelAddressSpace();
        return;
    }
    Arch::ThreadPointer::Write(context->thread_pointer);
#if defined(ARCH_x86_64)
    Arch::X86_64::RunUserTest(entry, stack_pointer, argument, context);
#elif defined(ARCH_aarch64)
    Arch::AArch64::RunUserTest(entry, stack_pointer, argument, context);
#endif
    Memory::ActivateKernelAddressSpace();
}

// A thread's task; its result is the value ThreadJoin reports.
uint64_t RunThread(void* context)
{
    auto* thread = static_cast<ThreadRecord*>(context);
    RunInUserMode(&thread->process->program, thread->entry, thread->stack_pointer, thread->block,
                  &thread->context);
    if (!thread->context.thread_exit_only)
    {
        ExitProcess(thread->process, thread->context.exit_status);
    }
    return thread->context.exit_status;
}

uint64_t ThreadCreateSyscall(void* context, uint64_t entry, uint64_t first, uint64_t second)
{
    auto* process = static_cast<ProcessRecord*>(context);
    UserExecutionContext* caller = CallerContext();
    if (entry == 0 || entry >= UserAddressLimit)
    {
        return User::SyscallErrorInvalidArgument;
    }
    ThreadRecord* thread = nullptr;
    uint32_t slot = 0;
    {
        Sync::SpinLockGuard guard(process_lock);
        if (process->exiting)
        {
            return User::SyscallErrorInterrupted;
        }
        for (uint32_t index = 0; index < User::MaximumThreads - 1 && thread == nullptr; ++index)
        {
            ThreadRecord& candidate = process->threads[index];
            // A detached thread that has ended gives its slot back here.
            if (candidate.id != 0 && candidate.detached && candidate.task != 0 &&
                !candidate.joining &&
                Scheduler::GetState(candidate.task) == Scheduler::TaskState::Complete)
            {
                Scheduler::ReapTask(candidate.task);
                candidate.id = 0;
                candidate.task = 0;
            }
            if (candidate.id == 0)
            {
                thread = &candidate;
                slot = index + 1;
            }
        }
        if (thread == nullptr)
        {
            return User::SyscallErrorWouldBlock;
        }
        thread->id = process->next_thread_id++;
        thread->task = 0;
        thread->joining = false;
        thread->detached = false;
    }
    UserProgram& program = process->program;
    {
        Sync::SpinLockGuard guard(program.memory_lock);
        program.stack_slots |= 1U << slot;
    }
    const uint64_t stack_top =
        ThreadStacks::Top(program.layout.stack_top, UserStackRegionPages, slot);
    uint64_t thread_pointer = 0;
    uint64_t area_bottom = 0;
    const bool area_ready = SetUpThreadArea(&program, stack_top, &thread_pointer, &area_bottom);
    const uint64_t block = area_bottom - 2 * sizeof(uint64_t);
    const uint64_t values[2] = {first, second};
    if (!area_ready || !CopyToCurrentUser(caller, block, values, sizeof(values)))
    {
        Sync::SpinLockGuard guard(process_lock);
        thread->id = 0;
        return User::SyscallErrorNoMemory;
    }
    thread->process = process;
    thread->entry = entry;
    thread->block = block;
#if defined(ARCH_x86_64)
    // As at any function's start: 8 bytes past a 16-byte boundary.
    thread->stack_pointer = block - 8;
#else
    thread->stack_pointer = block;
#endif
    const UserExecutionContext& main_context = program.execution_context;
    thread->context = {
        .address_space_root_physical_address = main_context.address_space_root_physical_address,
        .kernel_stack_pointer = 0,
        .previous_kernel_stack_pointer = 0,
        .exit_status = User::ExitStatusFault,
        .active = false,
        .exit_requested = false,
        .preemption_enabled = true,
        .syscall_handlers = main_context.syscall_handlers,
        .syscall_context = main_context.syscall_context,
        .program = main_context.program,
        .signals = caller->signals,
        .thread_id = thread->id,
        .thread_exit_only = false,
        .thread_pointer = thread_pointer,
        .stopped = false,
        .restart_argument = 0,
    };
    // A new thread keeps the caller's mask and the process's actions, with nothing pending.
    thread->context.signals.pending = 0;
    Scheduler::TaskId task = 0;
    if (!Scheduler::CreateTask(RunThread, thread, &task))
    {
        Sync::SpinLockGuard guard(process_lock);
        thread->id = 0;
        return User::SyscallErrorNoMemory;
    }
    Sync::SpinLockGuard guard(process_lock);
    thread->task = task;
    thread->context.stopped = process->stopped;
    // The process may have begun exiting while the task was created.
    if (process->exiting)
    {
        Signals::Send(&thread->context.signals, User::SignalKill);
        Scheduler::WakeTask(task);
    }
    return thread->id;
}

uint64_t ThreadJoinSyscall(void* context, uint64_t thread_id, uint64_t value)
{
    auto* process = static_cast<ProcessRecord*>(context);
    if (thread_id == CallerContext()->thread_id || thread_id == 1)
    {
        return User::SyscallErrorInvalidArgument;
    }
    if (value != 0 && !UserRangeWritable(*process, value, sizeof(uint64_t)))
    {
        return User::SyscallErrorBadAddress;
    }
    ThreadRecord* thread = nullptr;
    {
        Sync::SpinLockGuard guard(process_lock);
        for (ThreadRecord& candidate : process->threads)
        {
            if (candidate.id == thread_id && candidate.task != 0)
            {
                thread = &candidate;
            }
        }
        if (thread == nullptr)
        {
            return User::SyscallErrorNotFound;
        }
        if (thread->joining || thread->detached)
        {
            return User::SyscallErrorInvalidArgument;
        }
        thread->joining = true;
    }
    uint64_t result = 0;
    if (!Scheduler::Wait(thread->task, &result, CallerInterruptedWhileWaiting))
    {
        Sync::SpinLockGuard guard(process_lock);
        thread->joining = false;
        return User::SyscallErrorInterrupted;
    }
    Scheduler::ReapTask(thread->task);
    // The slot stays taken until the stack's pages are gone from every CPU.
    Memory::ReleaseThreadStack(process->program,
                               static_cast<uint32_t>(thread - process->threads) + 1);
    {
        Sync::SpinLockGuard guard(process_lock);
        thread->task = 0;
        thread->joining = false;
        thread->id = 0;
    }
    if (value != 0 && !CopyToUser(*process, value, &result, sizeof(result)))
    {
        return User::SyscallErrorBadAddress;
    }
    return 0;
}

uint64_t ThreadIdSyscall(void*)
{
    return CallerContext()->thread_id;
}

uint64_t ThreadDetachSyscall(void* context, uint64_t thread_id)
{
    auto* process = static_cast<ProcessRecord*>(context);
    Sync::SpinLockGuard guard(process_lock);
    for (ThreadRecord& thread : process->threads)
    {
        if (thread.id != thread_id || thread.task == 0)
        {
            continue;
        }
        if (thread.joining || thread.detached)
        {
            return User::SyscallErrorInvalidArgument;
        }
        thread.detached = true;
        if (Scheduler::GetState(thread.task) == Scheduler::TaskState::Complete)
        {
            Scheduler::ReapTask(thread.task);
            thread.id = 0;
            thread.task = 0;
        }
        return 0;
    }
    return User::SyscallErrorNotFound;
}

bool ReadUserWord(const void* owner, uint64_t address, uint32_t* value)
{
    return CopyFromUser(*static_cast<const ProcessRecord*>(owner), address, value, sizeof(*value));
}

// The word must be 4-byte aligned; a wait of 0 milliseconds has no time limit.
uint64_t FutexWaitSyscall(void* context, uint64_t address, uint64_t expected, uint64_t milliseconds)
{
    const uint64_t ticks_per_second = Time::TicksPerSecond();
    if (address % sizeof(uint32_t) != 0 || expected > UINT32_MAX || ticks_per_second == 0 ||
        milliseconds > 24ULL * 60 * 60 * 1000)
    {
        return User::SyscallErrorInvalidArgument;
    }
    const uint64_t deadline =
        milliseconds == 0 ? 0 : Time::TickCount() + (milliseconds * ticks_per_second + 999) / 1000;
    return Futex::Wait(context, address, static_cast<uint32_t>(expected), deadline, ReadUserWord,
                       CallerInterrupted);
}

uint64_t FutexWakeSyscall(void* context, uint64_t address, uint64_t count)
{
    if (address % sizeof(uint32_t) != 0)
    {
        return User::SyscallErrorInvalidArgument;
    }
    return Futex::Wake(context, address, count);
}

// The scheduler calls this with its lock held, so it takes none; the process is dying once a
// signal has set the flag, and SendSignalLocked wakes the waiting task after that.
bool ProcessExiting(const void* process) NO_THREAD_SAFETY_ANALYSIS
{
    return static_cast<const ProcessRecord*>(process)->exiting;
}

// Every thread but the main one, which the process's own task runs, has ended once this returns.
// While the process is not exiting, the main thread has only called pthread_exit: a thread that
// ended stays joinable for as long as another thread runs to join it, and the rest are reaped
// once none does, since nobody is left to join them.
void WaitForThreads(ProcessRecord* process)
{
    for (;;)
    {
        ThreadRecord* thread = nullptr;
        Scheduler::TaskId running = 0;
        bool remaining = false;
        bool alive = false;
        bool exiting = false;
        {
            Sync::SpinLockGuard guard(process_lock);
            exiting = process->exiting;
            for (const ThreadRecord& candidate : process->threads)
            {
                remaining = remaining || candidate.id != 0;
                if (candidate.id == 0)
                {
                    continue;
                }
                // A thread with no task yet is being created. One whose task is Empty was reaped
                // by a joiner, which clears the record next.
                const bool started = candidate.task != 0;
                const Scheduler::TaskState state =
                    started ? Scheduler::GetState(candidate.task) : Scheduler::TaskState::Empty;
                const bool done = state == Scheduler::TaskState::Complete ||
                                  (started && state == Scheduler::TaskState::Empty);
                if (!done)
                {
                    alive = true;
                    if (started && running == 0)
                    {
                        running = candidate.task;
                    }
                }
            }
            for (ThreadRecord& candidate : process->threads)
            {
                if (candidate.id == 0 || candidate.task == 0 || candidate.joining)
                {
                    continue;
                }
                const bool ended =
                    Scheduler::GetState(candidate.task) == Scheduler::TaskState::Complete;
                if (exiting || (ended && !alive))
                {
                    thread = &candidate;
                    thread->joining = true;
                    break;
                }
            }
        }
        if (thread == nullptr)
        {
            if (!remaining)
            {
                return;
            }
            if (running != 0 && !exiting)
            {
                // Woken when that thread ends, or when SIGKILL reaches this task.
                Scheduler::Wait(running, nullptr, ProcessExiting, process);
            }
            else
            {
                // A thread still being created, or joined by another, ends soon.
                Scheduler::Yield();
            }
            continue;
        }
        Scheduler::Wait(thread->task, nullptr);
        Scheduler::ReapTask(thread->task);
        Sync::SpinLockGuard guard(process_lock);
        thread->task = 0;
        thread->joining = false;
        thread->id = 0;
    }
}

void SignalGroup(uint64_t group, int signal)
{
    Sync::SpinLockGuard guard(process_lock);
    for (ProcessRecord* candidate = process_list; candidate != nullptr; candidate = candidate->next)
    {
        if (candidate->group == group)
        {
            SendSignalLocked(candidate, signal);
        }
    }
}

void HangUpSession(Terminals::Terminal* terminal, uint64_t session)
{
    {
        Sync::SpinLockGuard guard(process_lock);
        for (ProcessRecord* candidate = process_list; candidate != nullptr;
             candidate = candidate->next)
        {
            if (candidate->session == session && candidate->terminal == terminal)
            {
                candidate->terminal = nullptr;
                SendSignalLocked(candidate, User::SignalHangUp);
            }
        }
    }
    Console::NotifyStatusChanged();
}

// A terminal, or a pty master standing for its slave's. A master's holder is never an outsider,
// and its terminal has no hang-up generation.
uint64_t FindTerminalOrMaster(ProcessRecord* process, uint64_t descriptor, Files::TerminalUse* use,
                              bool* master)
{
    const uint64_t found = Files::FindTerminal(&process->files, descriptor, use);
    *master = false;
    if (found != User::SyscallErrorNotTerminal)
    {
        return found;
    }
    PseudoTerminals::Pair* pair;
    if (Files::FindPseudoTerminal(&process->files, descriptor, &pair) != 0)
    {
        return found;
    }
    *use = {PseudoTerminals::TerminalOf(pair), Terminals::Exempt, true};
    *master = true;
    return 0;
}

uint64_t TerminalSizeSyscall(void* context, uint64_t descriptor)
{
    auto* process = static_cast<ProcessRecord*>(context);
    Files::TerminalUse use;
    bool master;
    const uint64_t found = FindTerminalOrMaster(process, descriptor, &use, &master);
    if (found != 0)
    {
        return found;
    }
    Terminals::Terminal* const terminal = use.terminal;
    if (terminal->Stale(use.generation))
    {
        return User::SyscallErrorInputOutput;
    }
    uint32_t rows = 0;
    uint32_t columns = 0;
    terminal->Size(&rows, &columns);
    return (static_cast<uint64_t>(rows) << 32) | columns;
}

uint64_t TerminalModeSyscall(void* context, uint64_t descriptor, uint64_t new_settings,
                             uint64_t old_settings)
{
    auto* process = static_cast<ProcessRecord*>(context);
    Files::TerminalUse use;
    const uint64_t found = Files::FindTerminal(&process->files, descriptor, &use);
    if (found != 0)
    {
        return found;
    }
    Terminals::Terminal* const terminal = use.terminal;
    if (terminal->Stale(use.generation))
    {
        return User::SyscallErrorInputOutput;
    }
    User::TerminalSettings requested;
    if (new_settings != 0 && !CopyFromUser(*process, new_settings, &requested, sizeof(requested)))
    {
        return User::SyscallErrorBadAddress;
    }
    if (old_settings != 0 && !UserRangeWritable(*process, old_settings, sizeof(requested)))
    {
        return User::SyscallErrorBadAddress;
    }
    if (new_settings != 0 &&
        ((requested.flags & ~User::TerminalFlags) != 0 || requested.reserved != 0))
    {
        return User::SyscallErrorInvalidArgument;
    }
    if (new_settings != 0)
    {
        const uint64_t access =
            CheckBackgroundAccess(*process, terminal, User::SignalTerminalOutput);
        if (access != 0)
        {
            return access;
        }
    }
    const User::TerminalSettings previous = terminal->Settings();
    if (new_settings != 0)
    {
        const uint64_t set = terminal->SetSettings(
            requested, process->id, {terminal->AccessGroup(CallerOf(*process)), use.generation});
        if (set != 0)
        {
            return set;
        }
    }
    if (old_settings != 0 && !CopyToUser(*process, old_settings, &previous, sizeof(previous)))
    {
        return User::SyscallErrorBadAddress;
    }
    return 0;
}

// The real uid decides, not the effective one: a setuid program keeps its caller's, so it cannot
// pin the consoles for a caller who may not.
uint64_t HoldSwitchSyscall(ProcessRecord* process, uint64_t argument)
{
    if (argument > 1)
    {
        return User::SyscallErrorInvalidArgument;
    }
    const Security::Snapshot credentials = TakeCredentials(process);
    if (!credentials || credentials->real_user != 0 ||
        !Security::Has(*credentials, User::RightSeat))
    {
        return User::SyscallErrorNotPermitted;
    }
    if (argument == 0)
    {
        return Console::ReleaseSwitchHold(process);
    }
    const uint32_t console = Console::IndexOf(ControllingTerminal(*process).terminal);
    if (console >= Console::Count)
    {
        return User::SyscallErrorNotTerminal;
    }
    return Console::HoldSwitch(process, OwnSession(*process), console);
}

uint64_t FlushSyscall(ProcessRecord* process, uint64_t descriptor, uint64_t argument)
{
    if (argument != 0)
    {
        return User::SyscallErrorInvalidArgument;
    }
    Files::TerminalUse use;
    const uint64_t found = Files::FindTerminal(&process->files, descriptor, &use);
    if (found != 0)
    {
        return found;
    }
    Terminals::Terminal* const terminal = use.terminal;
    if (terminal->Stale(use.generation))
    {
        return User::SyscallErrorInputOutput;
    }
    const uint64_t access = CheckBackgroundAccess(*process, terminal, User::SignalTerminalInput);
    if (access != 0)
    {
        return access;
    }
    return terminal->DiscardInput({terminal->AccessGroup(CallerOf(*process)), use.generation});
}

uint64_t TerminalControlSyscall(void* context, uint64_t descriptor, uint64_t request,
                                uint64_t argument)
{
    auto* process = static_cast<ProcessRecord*>(context);
    if (request == User::TerminalControlHoldSwitch)
    {
        return HoldSwitchSyscall(process, argument);
    }
    if (request == User::TerminalControlFlush)
    {
        return FlushSyscall(process, descriptor, argument);
    }
    if (request == User::TerminalControlSetSize)
    {
        Files::TerminalUse use;
        bool master;
        const uint64_t found = FindTerminalOrMaster(process, descriptor, &use, &master);
        if (found != 0)
        {
            return found;
        }
        const auto rows = static_cast<uint32_t>(argument >> 32);
        const auto columns = static_cast<uint32_t>(argument);
        if (rows > User::MaximumTerminalDimension || columns > User::MaximumTerminalDimension)
        {
            return User::SyscallErrorInvalidArgument;
        }
        const Terminals::Access access = {master ? Terminals::AnyGroup
                                                 : use.terminal->AccessGroup(CallerOf(*process)),
                                          use.generation};
        return use.terminal->SetSize(rows, columns, access);
    }
    PseudoTerminals::Pair* pair;
    const uint64_t found = Files::FindPseudoTerminal(&process->files, descriptor, &pair);
    if (found != 0)
    {
        return found;
    }
    switch (request)
    {
    case User::TerminalControlNumber:
        return PseudoTerminals::Number(pair);
    case User::TerminalControlLock:
        if (argument > 1)
        {
            return User::SyscallErrorInvalidArgument;
        }
        PseudoTerminals::SetLocked(pair, argument == 1);
        return 0;
    default:
        return User::SyscallErrorInvalidArgument;
    }
}

// Waits until a signal arrives; the program then takes it on the way back to user mode.
uint64_t PauseSyscall(void*)
{
    while (!CallerInterrupted())
    {
        Scheduler::SleepUntil(Time::TickCount() + Time::TicksPerSecond());
    }
    return User::SyscallErrorInterrupted;
}

uint64_t PipeSyscall(void* context, uint64_t descriptors, uint64_t flags)
{
    auto* process = static_cast<ProcessRecord*>(context);
    uint64_t ends[2];
    if (!UserRangeWritable(*process, descriptors, sizeof(ends)))
    {
        return User::SyscallErrorBadAddress;
    }
    const uint64_t result =
        Files::CreatePipe(&process->files, flags, &ends[0], &ends[1], process->program.payer);
    if (User::IsSyscallError(result))
    {
        return result;
    }
    if (!CopyToUser(*process, descriptors, ends, sizeof(ends)))
    {
        Files::Close(&process->files, ends[0]);
        Files::Close(&process->files, ends[1]);
        return User::SyscallErrorBadAddress;
    }
    return 0;
}

uint64_t SocketSyscall(void* context, uint64_t family, uint64_t type, uint64_t protocol)
{
    auto* process = static_cast<ProcessRecord*>(context);
    if (family == User::SocketFamilyLocal)
    {
        return LocalSockets::Calls::CreateSocket(LocalCaller(process), type, protocol);
    }
    return Files::CreateSocket(&process->files, family, type, protocol, process->program.payer);
}

uint64_t SocketPairSyscall(void* context, uint64_t family, uint64_t type, uint64_t descriptors)
{
    auto* process = static_cast<ProcessRecord*>(context);
    return LocalSockets::Calls::CreatePair(LocalCaller(process), family, type, descriptors);
}

uint64_t CopySocketAddressFromUser(const ProcessRecord& process, uint64_t address,
                                   Network::Sockets::Endpoint* endpoint)
{
    User::SocketAddress user_address;
    if (!CopyFromUser(process, address, &user_address, sizeof(user_address)))
    {
        return User::SyscallErrorBadAddress;
    }
    *endpoint = Network::Sockets::FromUserAddress(user_address);
    return 0;
}

// Security::MayUseAddress on the caller's rights (5.1). Decided before the socket changes.
uint64_t CheckAddressUse(ProcessRecord* process, Security::AddressUse use, uint16_t port)
{
    const Security::Snapshot credentials = TakeCredentials(process);
    return credentials && Security::MayUseAddress(credentials->rights, use, port)
               ? 0
               : User::SyscallErrorNotPermitted;
}

uint64_t BindSyscall(void* context, uint64_t descriptor, uint64_t address)
{
    auto* process = static_cast<ProcessRecord*>(context);
    if (IsLocalSocket(process, descriptor))
    {
        return WithCredentials(process, [&](const LocalSockets::Calls::Caller& caller)
                               { return LocalSockets::Calls::Bind(caller, descriptor, address); });
    }
    Files::FileHold hold;
    uint64_t result = Files::FindSocket(&process->files, descriptor, &hold);
    Network::Sockets::Endpoint local;
    if (!User::IsSyscallError(result))
    {
        result = CopySocketAddressFromUser(*process, address, &local);
    }
    if (!User::IsSyscallError(result))
    {
        result = CheckAddressUse(process, Security::AddressUse::Bind, local.port);
    }
    return User::IsSyscallError(result) ? result : Network::Sockets::Bind(hold.Socket(), local);
}

// The IP path of SendTo and SendMessage, after the descriptor and the request are known.
uint64_t SendIpMessage(ProcessRecord* process, const Files::FileHold& hold, bool nonblocking,
                       const User::SocketMessage& request, uint64_t flags)
{
    if ((flags & ~(User::SocketMessageNoSignal | User::SocketMessageDontWait)) != 0)
    {
        return User::SyscallErrorInvalidArgument;
    }
    Network::Sockets::Endpoint destination;
    if (request.address != 0)
    {
        const uint64_t copied = CopySocketAddressFromUser(*process, request.address, &destination);
        if (User::IsSyscallError(copied))
        {
            return copied;
        }
        const uint64_t allowed =
            CheckAddressUse(process, Security::AddressUse::SendTo, destination.port);
        if (User::IsSyscallError(allowed))
        {
            return allowed;
        }
    }
    return SendSocketData(process, hold.Socket(), request.buffer, request.length,
                          request.address != 0 ? &destination : nullptr,
                          (flags & User::SocketMessageNoSignal) == 0,
                          nonblocking || (flags & User::SocketMessageDontWait) != 0);
}

uint64_t SendToSyscall(void* context, uint64_t descriptor, uint64_t message, uint64_t flags)
{
    auto* process = static_cast<ProcessRecord*>(context);
    if (IsLocalSocket(process, descriptor))
    {
        return LocalSockets::Calls::SendTo(LocalCaller(process), descriptor, message, flags);
    }
    Files::FileHold hold;
    bool nonblocking = false;
    const uint64_t found = Files::FindSocket(&process->files, descriptor, &hold, &nonblocking);
    if (User::IsSyscallError(found))
    {
        return found;
    }
    User::SocketMessage request;
    if (!CopyFromUser(*process, message, &request, sizeof(request)))
    {
        return User::SyscallErrorBadAddress;
    }
    return SendIpMessage(process, hold, nonblocking, request, flags);
}

// An IP socket takes one buffer and no descriptors, and sends it as SendTo does without an
// address.
uint64_t SendMessageSyscall(void* context, uint64_t descriptor, uint64_t message, uint64_t flags)
{
    auto* process = static_cast<ProcessRecord*>(context);
    if (IsLocalSocket(process, descriptor))
    {
        return LocalSockets::Calls::SendMessage(LocalCaller(process), descriptor, message, flags);
    }
    Files::FileHold hold;
    bool nonblocking = false;
    const uint64_t found = Files::FindSocket(&process->files, descriptor, &hold, &nonblocking);
    if (User::IsSyscallError(found))
    {
        return found;
    }
    User::SocketMessageHeader header;
    if (!CopyFromUser(*process, message, &header, sizeof(header)))
    {
        return User::SyscallErrorBadAddress;
    }
    if (header.descriptor_count != 0)
    {
        return User::SyscallErrorInvalidArgument;
    }
    return SendIpMessage(process, hold, nonblocking, {header.buffer, header.length, 0}, flags);
}

uint64_t ReceiveFromSyscall(void* context, uint64_t descriptor, uint64_t message, uint64_t flags)
{
    auto* process = static_cast<ProcessRecord*>(context);
    if (IsLocalSocket(process, descriptor))
    {
        return LocalSockets::Calls::ReceiveFrom(LocalCaller(process), descriptor, message, flags);
    }
    Files::FileHold hold;
    bool nonblocking = false;
    const uint64_t found = Files::FindSocket(&process->files, descriptor, &hold, &nonblocking);
    if (User::IsSyscallError(found))
    {
        return found;
    }
    User::SocketMessage request;
    if (!CopyFromUser(*process, message, &request, sizeof(request)))
    {
        return User::SyscallErrorBadAddress;
    }
    if ((flags & ~User::SocketMessageDontWait) != 0)
    {
        return User::SyscallErrorInvalidArgument;
    }
    return ReceiveSocketData(process, hold.Socket(), request.buffer, request.length,
                             request.address,
                             nonblocking || (flags & User::SocketMessageDontWait) != 0);
}

// An IP socket receives as ReceiveFrom does without an address, and reports no descriptors.
uint64_t ReceiveMessageSyscall(void* context, uint64_t descriptor, uint64_t message, uint64_t flags)
{
    auto* process = static_cast<ProcessRecord*>(context);
    if (IsLocalSocket(process, descriptor))
    {
        return LocalSockets::Calls::ReceiveMessage(LocalCaller(process), descriptor, message,
                                                   flags);
    }
    Files::FileHold hold;
    bool nonblocking = false;
    const uint64_t found = Files::FindSocket(&process->files, descriptor, &hold, &nonblocking);
    if (User::IsSyscallError(found))
    {
        return found;
    }
    User::SocketMessageHeader header;
    if (!CopyFromUser(*process, message, &header, sizeof(header)))
    {
        return User::SyscallErrorBadAddress;
    }
    constexpr uint64_t Tail = offsetof(User::SocketMessageHeader, descriptor_count);
    const uint32_t outcome[2] = {0, 0};
    if ((flags & ~User::SocketMessageDontWait) != 0)
    {
        return User::SyscallErrorInvalidArgument;
    }
    if (!UserRangeWritable(*process, message + Tail, sizeof(outcome)))
    {
        return User::SyscallErrorBadAddress;
    }
    const uint64_t received =
        ReceiveSocketData(process, hold.Socket(), header.buffer, header.length, 0,
                          nonblocking || (flags & User::SocketMessageDontWait) != 0);
    if (!User::IsSyscallError(received) &&
        !CopyToUser(*process, message + Tail, outcome, sizeof(outcome)))
    {
        return User::SyscallErrorBadAddress;
    }
    return received;
}

uint64_t ConnectSyscall(void* context, uint64_t descriptor, uint64_t address)
{
    auto* process = static_cast<ProcessRecord*>(context);
    if (IsLocalSocket(process, descriptor))
    {
        return WithCredentials(
            process, [&](const LocalSockets::Calls::Caller& caller)
            { return LocalSockets::Calls::Connect(caller, descriptor, address); });
    }
    Files::FileHold hold;
    bool nonblocking = false;
    uint64_t result = Files::FindSocket(&process->files, descriptor, &hold, &nonblocking);
    Network::Sockets::Endpoint remote;
    if (!User::IsSyscallError(result))
    {
        result = CopySocketAddressFromUser(*process, address, &remote);
    }
    if (!User::IsSyscallError(result))
    {
        result = CheckAddressUse(process, Security::AddressUse::Connect, remote.port);
    }
    return User::IsSyscallError(result)
               ? result
               : Network::Sockets::Connect(hold.Socket(), remote, CallerInterrupted, nonblocking);
}

uint64_t ListenSyscall(void* context, uint64_t descriptor, uint64_t backlog)
{
    auto* process = static_cast<ProcessRecord*>(context);
    if (IsLocalSocket(process, descriptor))
    {
        return WithCredentials(
            process, [&](const LocalSockets::Calls::Caller& caller)
            { return LocalSockets::Calls::Listen(caller, descriptor, backlog); });
    }
    Files::FileHold hold;
    uint64_t result = Files::FindSocket(&process->files, descriptor, &hold);
    if (!User::IsSyscallError(result))
    {
        result = CheckAddressUse(process, Security::AddressUse::Listen, 0);
    }
    return User::IsSyscallError(result) ? result : Network::Sockets::Listen(hold.Socket(), backlog);
}

uint64_t AcceptSyscall(void* context, uint64_t descriptor, uint64_t address, uint64_t flags)
{
    auto* process = static_cast<ProcessRecord*>(context);
    if (IsLocalSocket(process, descriptor))
    {
        return LocalSockets::Calls::Accept(LocalCaller(process), descriptor, address, flags);
    }
    Files::FileHold hold;
    bool nonblocking = false;
    const uint64_t found = Files::FindSocket(&process->files, descriptor, &hold, &nonblocking);
    if (User::IsSyscallError(found))
    {
        return found;
    }
    if ((flags & ~(User::SocketCloseOnExec | User::SocketNonBlocking)) != 0)
    {
        return User::SyscallErrorInvalidArgument;
    }
    if (address != 0 && !UserRangeWritable(*process, address, sizeof(User::SocketAddress)))
    {
        return User::SyscallErrorBadAddress;
    }
    Network::Sockets::Socket* connection;
    Network::Sockets::Endpoint peer;
    const uint64_t accepted =
        Network::Sockets::Accept(hold.Socket(), &connection, &peer, CallerInterrupted, nonblocking);
    if (User::IsSyscallError(accepted))
    {
        return accepted;
    }
    const uint64_t added = Files::AddSocket(&process->files, connection, flags);
    if (User::IsSyscallError(added) || address == 0)
    {
        return added;
    }
    const User::SocketAddress user_address = Network::Sockets::ToUserAddress(peer);
    if (!CopyToUser(*process, address, &user_address, sizeof(user_address)))
    {
        Files::Close(&process->files, added);
        return User::SyscallErrorBadAddress;
    }
    return added;
}

uint64_t ShutdownSocketSyscall(void* context, uint64_t descriptor, uint64_t how)
{
    auto* process = static_cast<ProcessRecord*>(context);
    if (IsLocalSocket(process, descriptor))
    {
        return LocalSockets::Calls::Shutdown(LocalCaller(process), descriptor, how);
    }
    Files::FileHold hold;
    const uint64_t found = Files::FindSocket(&process->files, descriptor, &hold);
    return User::IsSyscallError(found) ? found : Network::Sockets::Shutdown(hold.Socket(), how);
}

uint64_t SocketNameSyscall(void* context, uint64_t descriptor, uint64_t address, uint64_t peer)
{
    auto* process = static_cast<ProcessRecord*>(context);
    if (IsLocalSocket(process, descriptor))
    {
        return LocalSockets::Calls::SocketName(LocalCaller(process), descriptor, address, peer);
    }
    Files::FileHold hold;
    const uint64_t found = Files::FindSocket(&process->files, descriptor, &hold);
    if (User::IsSyscallError(found))
    {
        return found;
    }
    if (peer > 1)
    {
        return User::SyscallErrorInvalidArgument;
    }
    Network::Sockets::Endpoint endpoint;
    const uint64_t named = Network::Sockets::Name(hold.Socket(), peer == 1, &endpoint);
    if (User::IsSyscallError(named))
    {
        return named;
    }
    const User::SocketAddress user_address = Network::Sockets::ToUserAddress(endpoint);
    return CopyToUser(*process, address, &user_address, sizeof(user_address))
               ? 0
               : User::SyscallErrorBadAddress;
}

int16_t TerminalPollEvents(ProcessRecord* process, uint64_t descriptor)
{
    Files::TerminalUse use;
    if (Files::FindTerminal(&process->files, descriptor, &use) != 0)
    {
        return User::PollInvalid;
    }
    Terminals::Terminal* const terminal = use.terminal;
    // Reads end at once, or fail, and writes fail.
    if (terminal->HungUp() || terminal->Stale(use.generation))
    {
        return static_cast<int16_t>(User::PollReadable | User::PollWritable | User::PollHangUp);
    }
    const uint64_t group = terminal->AccessGroup(CallerOf(*process));
    // Readable, so the caller reads and learns of its error at once instead of waiting.
    if (group == Terminals::Outsider)
    {
        return static_cast<int16_t>(User::PollReadable | User::PollWritable);
    }
    const bool readable = terminal->HasInput({group, use.generation});
    return static_cast<int16_t>(User::PollWritable | (readable ? User::PollReadable : 0));
}

// Poll's entries live on the heap, since their number follows the descriptor limit and the kernel
// stack is 16 KiB.
struct PollBuffer
{
    explicit PollBuffer(uint64_t size)
        : entries(size == 0 ? nullptr : static_cast<User::PollDescriptor*>(Memory::Allocate(size)))
    {
    }
    ~PollBuffer()
    {
        if (entries != nullptr)
        {
            Memory::Deallocate(entries);
        }
    }
    PollBuffer(const PollBuffer&) = delete;
    PollBuffer& operator=(const PollBuffer&) = delete;

    User::PollDescriptor* entries;
};

uint64_t PollSyscall(void* context, uint64_t descriptors, uint64_t count, uint64_t milliseconds)
{
    auto* process = static_cast<ProcessRecord*>(context);
    User::ResourceLimits limits = {};
    Files::DescriptorLimits(&process->files, nullptr, &limits);
    if (count > limits.current)
    {
        return User::SyscallErrorInvalidArgument;
    }
    const uint64_t size = count * sizeof(User::PollDescriptor);
    const PollBuffer buffer(size);
    if (count != 0 && buffer.entries == nullptr)
    {
        return User::SyscallErrorNoMemory;
    }
    User::PollDescriptor* entries = buffer.entries;
    if (!UserRangeWritable(*process, descriptors, size) ||
        !CopyFromUser(*process, descriptors, entries, size))
    {
        return User::SyscallErrorBadAddress;
    }
    uint64_t deadline = 0;
    if (milliseconds != User::PollForever && milliseconds != 0)
    {
        deadline = Time::TickCount() + (milliseconds * Time::TicksPerSecond() + 999) / 1000;
    }
    for (;;)
    {
        const uint64_t generation = Poll::Generation();
        uint64_t ready = 0;
        bool terminal_polled = false;
        for (uint64_t index = 0; index < count; ++index)
        {
            User::PollDescriptor& entry = entries[index];
            entry.returned_events = 0;
            if (entry.descriptor < 0)
            {
                continue;
            }
            const auto descriptor = static_cast<uint64_t>(entry.descriptor);
            int16_t events;
            const Files::Kind kind = Files::KindOf(&process->files, descriptor);
            if (kind == Files::Kind::Terminal)
            {
                events = TerminalPollEvents(process, descriptor);
                terminal_polled = true;
            }
            else if (kind == Files::Kind::Framebuffer)
            {
                events = FramebufferPollEvents(process, descriptor);
            }
            else
            {
                events = Files::PollEvents(&process->files, descriptor);
                // A pty master becomes writable as the slave reads, which notifies nobody.
                terminal_polled = terminal_polled || kind == Files::Kind::PseudoTerminalMaster;
            }
            entry.returned_events = static_cast<int16_t>(
                events & (entry.events | User::PollError | User::PollHangUp | User::PollInvalid));
            if (entry.returned_events != 0)
            {
                ++ready;
            }
        }
        if (ready != 0 || milliseconds == 0 || (deadline != 0 && Time::TickCount() >= deadline))
        {
            return CopyToUser(*process, descriptors, entries, size) ? ready
                                                                    : User::SyscallErrorBadAddress;
        }
        if (CallerInterrupted())
        {
            return User::SyscallErrorInterrupted;
        }
        // Terminal input arrives without a notification, so a poll on a terminal looks again
        // every tick.
        uint64_t wake = deadline;
        if (terminal_polled && (wake == 0 || Time::TickCount() + 1 < wake))
        {
            wake = Time::TickCount() + 1;
        }
        Poll::WaitForChange(generation, wake);
    }
}

uint64_t SetSocketOptionSyscall(void* context, uint64_t descriptor, uint64_t option, uint64_t value)
{
    auto* process = static_cast<ProcessRecord*>(context);
    if (IsLocalSocket(process, descriptor))
    {
        return LocalSockets::Calls::SetOption(LocalCaller(process), descriptor, option, value);
    }
    Files::FileHold hold;
    const uint64_t found = Files::FindSocket(&process->files, descriptor, &hold);
    if (User::IsSyscallError(found))
    {
        return found;
    }
    if (option != User::SocketOptionReceiveTimeout)
    {
        return User::SyscallErrorOptionNotSupported;
    }
    return Network::Sockets::SetReceiveTimeout(hold.Socket(), value);
}

uint64_t GetSocketOptionSyscall(void* context, uint64_t descriptor, uint64_t option, uint64_t value)
{
    auto* process = static_cast<ProcessRecord*>(context);
    if (IsLocalSocket(process, descriptor))
    {
        return LocalSockets::Calls::GetOption(LocalCaller(process), descriptor, option, value);
    }
    Files::FileHold hold;
    const uint64_t found = Files::FindSocket(&process->files, descriptor, &hold);
    if (User::IsSyscallError(found))
    {
        return found;
    }
    if (option != User::SocketOptionReceiveTimeout && option != User::SocketOptionError)
    {
        return User::SyscallErrorOptionNotSupported;
    }
    // Checked first, so a bad pointer does not take the error away.
    if (!UserRangeWritable(*process, value, sizeof(uint64_t)))
    {
        return User::SyscallErrorBadAddress;
    }
    const uint64_t result = option == User::SocketOptionError
                                ? Network::Sockets::TakeError(hold.Socket())
                                : Network::Sockets::ReceiveTimeout(hold.Socket());
    return CopyToUser(*process, value, &result, sizeof(result)) ? 0 : User::SyscallErrorBadAddress;
}

// Settings are shared by every process; changing them needs NetAdmin, reading them is free.
uint64_t NetworkSettingsSyscall(void* context, uint64_t new_settings, uint64_t old_settings,
                                uint64_t changes)
{
    auto* process = static_cast<ProcessRecord*>(context);
    User::NetworkSettings settings;
    if (old_settings != 0)
    {
        if (!UserRangeWritable(*process, old_settings, sizeof(settings)))
        {
            return User::SyscallErrorBadAddress;
        }
        const uint64_t result = Network::ReadSettings(&settings);
        if (User::IsSyscallError(result))
        {
            return result;
        }
        if (!CopyToUser(*process, old_settings, &settings, sizeof(settings)))
        {
            return User::SyscallErrorBadAddress;
        }
    }
    if (changes == 0)
    {
        return 0;
    }
    {
        const Security::Snapshot credentials = TakeCredentials(process);
        if (!credentials || !Security::Has(*credentials, User::RightNetAdmin))
        {
            return User::SyscallErrorNotPermitted;
        }
    }
    if (new_settings == 0)
    {
        return User::SyscallErrorInvalidArgument;
    }
    if (!CopyFromUser(*process, new_settings, &settings, sizeof(settings)))
    {
        return User::SyscallErrorBadAddress;
    }
    return Network::ApplySettings(settings, changes);
}

uint64_t DescriptorFlagsSyscall(void* context, uint64_t descriptor, uint64_t set, uint64_t flags)
{
    return Files::DescriptorFlags(&static_cast<ProcessRecord*>(context)->files, descriptor,
                                  set != 0, flags);
}

uint64_t FileStatusFlagsSyscall(void* context, uint64_t descriptor, uint64_t set, uint64_t flags)
{
    return Files::StatusFlags(&static_cast<ProcessRecord*>(context)->files, descriptor, set != 0,
                              flags);
}

// Copies the path argument and passes it to one of the path-only Files calls.
uint64_t PathSyscall(void* context, uint64_t path,
                     uint64_t (*operation)(const char*, const Files::Caller&))
{
    const auto* process = static_cast<const ProcessRecord*>(context);
    const Memory::HeapObject<UserPath> path_text;
    const uint64_t copied = CopyPathFromUser(*process, path, path_text);
    if (copied != 0)
    {
        return copied;
    }
    const CallerView caller = TakeCaller(process);
    return caller.credentials ? operation(path_text->resolved, caller.Get())
                              : User::SyscallErrorNotPermitted;
}

uint64_t RemoveSyscall(void* context, uint64_t path)
{
    return PathSyscall(context, path, Files::Remove);
}

uint64_t MakeDirectorySyscall(void* context, uint64_t path, uint64_t mode)
{
    auto* process = static_cast<ProcessRecord*>(context);
    const Memory::HeapObject<UserPath> path_text;
    const uint64_t copied = CopyPathFromUser(*process, path, path_text);
    if (copied != 0)
    {
        return copied;
    }
    const CallerView caller = TakeCaller(process);
    return caller.credentials ? Files::MakeDirectory(path_text->resolved, caller.Get(), mode)
                              : User::SyscallErrorNotPermitted;
}

uint64_t ChangeModeSyscall(void* context, uint64_t path, uint64_t mode, uint64_t flags)
{
    auto* process = static_cast<ProcessRecord*>(context);
    const Memory::HeapObject<UserPath> path_text;
    const uint64_t copied = CopyPathFromUser(*process, path, path_text);
    if (copied != 0)
    {
        return copied;
    }
    const CallerView caller = TakeCaller(process);
    return caller.credentials ? Files::ChangeMode(path_text->resolved, mode, flags, caller.Get())
                              : User::SyscallErrorNotPermitted;
}

uint64_t ChangeOwnerSyscall(void* context, uint64_t path, uint64_t ids, uint64_t flags)
{
    auto* process = static_cast<ProcessRecord*>(context);
    const Memory::HeapObject<UserPath> path_text;
    const uint64_t copied = CopyPathFromUser(*process, path, path_text);
    if (copied != 0)
    {
        return copied;
    }
    const CallerView caller = TakeCaller(process);
    return caller.credentials ? Files::ChangeOwner(path_text->resolved, ids, flags, caller.Get())
                              : User::SyscallErrorNotPermitted;
}

uint64_t FileChangeModeSyscall(void* context, uint64_t descriptor, uint64_t mode)
{
    auto* process = static_cast<ProcessRecord*>(context);
    const CallerView caller = TakeCaller(process);
    return caller.credentials
               ? Files::FileChangeMode(&process->files, descriptor, mode, caller.Get())
               : User::SyscallErrorNotPermitted;
}

uint64_t FileChangeOwnerSyscall(void* context, uint64_t descriptor, uint64_t ids)
{
    auto* process = static_cast<ProcessRecord*>(context);
    const CallerView caller = TakeCaller(process);
    return caller.credentials
               ? Files::FileChangeOwner(&process->files, descriptor, ids, caller.Get())
               : User::SyscallErrorNotPermitted;
}

bool CopyFileTimeChange(const ProcessRecord& process, uint64_t address,
                        User::FileTimeChange* request)
{
    return CopyFromUser(process, address, request, sizeof(*request));
}

uint64_t SetFileTimesSyscall(void* context, uint64_t path, uint64_t times, uint64_t flags)
{
    auto* process = static_cast<ProcessRecord*>(context);
    const Memory::HeapObject<UserPath> path_text;
    const uint64_t copied = CopyPathFromUser(*process, path, path_text);
    if (copied != 0)
    {
        return copied;
    }
    User::FileTimeChange request{};
    if (times != 0 && !CopyFileTimeChange(*process, times, &request))
    {
        return User::SyscallErrorBadAddress;
    }
    const CallerView caller = TakeCaller(process);
    return caller.credentials
               ? Files::SetFileTimes(path_text->resolved, times != 0 ? &request : nullptr, flags,
                                     caller.Get())
               : User::SyscallErrorNotPermitted;
}

uint64_t FileSetFileTimesSyscall(void* context, uint64_t descriptor, uint64_t times)
{
    auto* process = static_cast<ProcessRecord*>(context);
    User::FileTimeChange request{};
    if (times != 0 && !CopyFileTimeChange(*process, times, &request))
    {
        return User::SyscallErrorBadAddress;
    }
    const CallerView caller = TakeCaller(process);
    return caller.credentials
               ? Files::FileSetFileTimes(&process->files, descriptor,
                                         times != 0 ? &request : nullptr, caller.Get())
               : User::SyscallErrorNotPermitted;
}

uint64_t AccessSyscall(void* context, uint64_t path, uint64_t wanted)
{
    auto* process = static_cast<ProcessRecord*>(context);
    const Memory::HeapObject<UserPath> path_text;
    const uint64_t copied = CopyPathFromUser(*process, path, path_text);
    if (copied != 0)
    {
        return copied;
    }
    const CallerView caller = TakeCaller(process);
    return caller.credentials ? Files::Access(path_text->resolved, wanted, caller.Get())
                              : User::SyscallErrorNotPermitted;
}

constexpr uint64_t MaximumFileMask = 0777;

uint64_t SetFileMaskSyscall(void* context, uint64_t mask)
{
    auto* process = static_cast<ProcessRecord*>(context);
    if (mask > MaximumFileMask)
    {
        return User::SyscallErrorInvalidArgument;
    }
    Sync::SpinLockGuard guard(process_lock);
    const uint32_t previous = process->file_mask;
    process->file_mask = static_cast<uint32_t>(mask);
    return previous;
}

uint64_t RemoveDirectorySyscall(void* context, uint64_t path)
{
    return PathSyscall(context, path, Files::RemoveDirectory);
}

uint64_t RenameSyscall(void* context, uint64_t from, uint64_t to, uint64_t flags)
{
    if ((flags & ~User::RenameNoReplace) != 0)
    {
        return User::SyscallErrorInvalidArgument;
    }
    auto* process = static_cast<ProcessRecord*>(context);
    const Memory::HeapObject<UserPath> from_text;
    const Memory::HeapObject<UserPath> to_text;
    uint64_t copied = CopyPathFromUser(*process, from, from_text);
    if (copied == 0)
    {
        copied = CopyPathFromUser(*process, to, to_text);
    }
    if (copied != 0)
    {
        return copied;
    }
    const CallerView caller = TakeCaller(process);
    return caller.credentials
               ? Files::Rename(from_text->resolved, to_text->resolved, caller.Get(), flags)
               : User::SyscallErrorNotPermitted;
}

uint64_t ChangeDirectorySyscall(void* context, uint64_t path)
{
    auto* process = static_cast<ProcessRecord*>(context);
    const Memory::HeapObject<UserPath> path_text;
    const uint64_t copied = CopyPathFromUser(*process, path, path_text);
    if (copied != 0)
    {
        return copied;
    }
    const CallerView caller = TakeCaller(process);
    return caller.credentials ? Files::ChangeDirectory(path_text->resolved,
                                                       process->working_directory, caller.Get())
                              : User::SyscallErrorNotPermitted;
}

// Whether directory is point or lies inside it, by characters alone, as both are resolved.
bool DirectoryWithin(const char* directory, const char* point)
{
    if (point[0] == '/' && point[1] == '\0')
    {
        return true;
    }
    size_t length = 0;
    while (point[length] != '\0' && directory[length] == point[length])
    {
        ++length;
    }
    return point[length] == '\0' && (directory[length] == '\0' || directory[length] == '/');
}

// Runs under the filesystem lock, which ChangeDirectory also holds while it writes a working
// directory.
bool AnyWorkingDirectoryWithin(const char* point)
{
    Sync::SpinLockGuard guard(process_lock);
    for (const ProcessRecord* process = process_list; process != nullptr; process = process->next)
    {
        if (DirectoryWithin(process->working_directory, point))
        {
            return true;
        }
    }
    return false;
}

struct MountText
{
    char source[User::MaximumPathLength];
    char type[User::MaximumPathLength];
};

uint64_t MountSyscall(void* context, uint64_t source, uint64_t target, uint64_t request_address)
{
    const auto* process = static_cast<const ProcessRecord*>(context);
    User::MountRequest request = {};
    if (!CopyFromUser(*process, request_address, &request, sizeof(request)))
    {
        return User::SyscallErrorBadAddress;
    }
    constexpr uint64_t Known = User::MountReadOnly | User::MountRemount | User::MountNoExecute |
                               User::MountOwner | User::MountSetuid;
    if ((request.flags & ~Known) != 0)
    {
        return User::SyscallErrorInvalidArgument;
    }
    VFS::MountFlags flags;
    flags.no_execute = (request.flags & User::MountNoExecute) != 0;
    flags.setuid = (request.flags & User::MountSetuid) != 0;
    if ((request.flags & User::MountOwner) != 0)
    {
        User::MountOwnerRequest owned = {};
        if (!CopyFromUser(*process, request_address, &owned, sizeof(owned)))
        {
            return User::SyscallErrorBadAddress;
        }
        if (owned.reserved != 0 || owned.owner == 0xFFFFFFFFU || flags.setuid ||
            (request.flags & User::MountRemount) != 0)
        {
            return User::SyscallErrorInvalidArgument;
        }
        flags.owned = true;
        flags.owner = owned.owner;
    }
    const Filesystem::MountMode mode = (request.flags & User::MountReadOnly) != 0
                                           ? Filesystem::MountMode::ReadOnly
                                           : Filesystem::MountMode::ReadWrite;
    const Memory::HeapObject<UserPath> target_text;
    if ((request.flags & User::MountRemount) != 0)
    {
        const uint64_t copied = CopyPathFromUser(*process, target, target_text);
        if (copied != 0)
        {
            return copied;
        }
        const CallerView caller = TakeCaller(process);
        return caller.credentials
                   ? Files::Remount(target_text->resolved, mode, caller.Get(), &flags)
                   : User::SyscallErrorNotPermitted;
    }
    const Memory::HeapObject<MountText> names;
    if (!names)
    {
        return User::SyscallErrorNoMemory;
    }
    uint64_t copied = CopyStringFromUser(*process, source, names->source, sizeof(names->source));
    if (copied == 0)
    {
        copied = CopyPathFromUser(*process, target, target_text);
    }
    if (copied == 0)
    {
        copied = CopyStringFromUser(*process, request.type, names->type, sizeof(names->type));
    }
    if (copied != 0)
    {
        return copied;
    }
    const CallerView caller = TakeCaller(process);
    return caller.credentials ? Files::Mount(names->source, target_text->resolved, names->type,
                                             caller.Get(), mode, flags)
                              : User::SyscallErrorNotPermitted;
}

uint64_t UnmountSyscall(void* context, uint64_t target)
{
    const auto* process = static_cast<const ProcessRecord*>(context);
    const Memory::HeapObject<UserPath> target_text;
    const uint64_t copied = CopyPathFromUser(*process, target, target_text);
    if (copied != 0)
    {
        return copied;
    }
    const CallerView caller = TakeCaller(process);
    return caller.credentials
               ? Files::Unmount(target_text->resolved, AnyWorkingDirectoryWithin, caller.Get())
               : User::SyscallErrorNotPermitted;
}

uint64_t EjectSyscall(void* context, uint64_t disk)
{
    const auto* process = static_cast<const ProcessRecord*>(context);
    char name[User::MaximumDiskNameLength];
    const uint64_t copied = CopyStringFromUser(*process, disk, name, sizeof(name));
    return copied != 0 ? copied : Files::Eject(name, AnyWorkingDirectoryWithin);
}

uint64_t ShutdownSyscall(void* context, uint64_t action)
{
    const auto* process = static_cast<const ProcessRecord*>(context);
    // Only session leaders, such as init and the shell, may stop the system.
    if (!IsSessionLeader(*process))
    {
        return User::SyscallErrorNotPermitted;
    }
    if (action != User::ShutdownPowerOff && action != User::ShutdownRestart)
    {
        return User::SyscallErrorInvalidArgument;
    }
    Power::Shutdown(action == User::ShutdownRestart ? Power::Action::Restart
                                                    : Power::Action::PowerOff,
                    process->id);
}

uint64_t CurrentDirectorySyscall(void* context, uint64_t buffer, uint64_t capacity)
{
    const auto* process = static_cast<const ProcessRecord*>(context);
    uint64_t length = 0;
    while (process->working_directory[length] != '\0')
    {
        ++length;
    }
    if (capacity <= length)
    {
        return User::SyscallErrorRange;
    }
    if (!CopyToUser(*process, buffer, process->working_directory, length + 1))
    {
        return User::SyscallErrorBadAddress;
    }
    return length;
}

uint64_t ReadDirectorySyscall(void* context, uint64_t path, uint64_t index, uint64_t entry)
{
    const auto* process = static_cast<const ProcessRecord*>(context);
    const Memory::HeapObject<UserPath> path_text;
    const Memory::HeapObject<User::DirectoryEntry> directory_entry;
    const uint64_t copied = CopyPathFromUser(*process, path, path_text);
    if (copied != 0)
    {
        return copied;
    }
    if (!directory_entry)
    {
        return User::SyscallErrorNoMemory;
    }
    if (!UserRangeWritable(*process, entry, sizeof(User::DirectoryEntry)))
    {
        return User::SyscallErrorBadAddress;
    }
    const CallerView caller = TakeCaller(process);
    if (!caller.credentials)
    {
        return User::SyscallErrorNotPermitted;
    }
    const uint64_t result =
        Files::ReadDirectory(path_text->resolved, index, &*directory_entry, caller.Get());
    if (User::IsSyscallError(result))
    {
        return result;
    }
    return CopyToUser(*process, entry, &*directory_entry, sizeof(User::DirectoryEntry))
               ? 0
               : User::SyscallErrorBadAddress;
}

uint64_t ReadDirectoryEntriesSyscall(void* context, uint64_t path, uint64_t read)
{
    const auto* process = static_cast<const ProcessRecord*>(context);
    const Memory::HeapObject<UserPath> path_text;
    const uint64_t copied = CopyPathFromUser(*process, path, path_text);
    if (copied != 0)
    {
        return copied;
    }
    User::DirectoryRead request{};
    if (!CopyFromUser(*process, read, &request, sizeof(request)) ||
        !UserRangeWritable(*process, read, sizeof(request)))
    {
        return User::SyscallErrorBadAddress;
    }
    if (request.capacity == 0)
    {
        return User::SyscallErrorInvalidArgument;
    }
    const uint64_t capacity = request.capacity < User::MaximumDirectoryBatch
                                  ? request.capacity
                                  : User::MaximumDirectoryBatch;
    if (!UserRangeWritable(*process, request.entries, capacity * sizeof(User::DirectoryEntry)))
    {
        return User::SyscallErrorBadAddress;
    }
    auto* entries = static_cast<User::DirectoryEntry*>(
        Memory::AllocateZeroed(capacity, sizeof(User::DirectoryEntry)));
    if (entries == nullptr)
    {
        return User::SyscallErrorNoMemory;
    }
    const CallerView caller = TakeCaller(process);
    uint64_t result = User::SyscallErrorNotPermitted;
    if (caller.credentials)
    {
        result = Files::ReadDirectoryEntries(path_text->resolved, &request.cursor, entries,
                                             static_cast<uint32_t>(capacity), caller.Get());
    }
    // The copies happen here, with no filesystem lock held.
    if (!User::IsSyscallError(result) &&
        (!CopyToUser(*process, request.entries, entries, result * sizeof(User::DirectoryEntry)) ||
         !CopyToUser(*process, read, &request.cursor, sizeof(request.cursor))))
    {
        result = User::SyscallErrorBadAddress;
    }
    Memory::Deallocate(entries);
    return result;
}

uint64_t CopyStatusToUser(const ProcessRecord& process, uint64_t address,
                          const User::FileStatus& status)
{
    return CopyToUser(process, address, &status, sizeof(status)) ? 0 : User::SyscallErrorBadAddress;
}

uint64_t StatSyscall(void* context, uint64_t path, uint64_t status)
{
    const auto* process = static_cast<const ProcessRecord*>(context);
    const Memory::HeapObject<UserPath> path_text;
    const uint64_t copied = CopyPathFromUser(*process, path, path_text);
    if (copied != 0)
    {
        return copied;
    }
    const CallerView caller = TakeCaller(process);
    if (!caller.credentials)
    {
        return User::SyscallErrorNotPermitted;
    }
    User::FileStatus file_status = {};
    const uint64_t result = Files::Stat(path_text->resolved, &file_status, caller.Get());
    return User::IsSyscallError(result) ? result : CopyStatusToUser(*process, status, file_status);
}

uint64_t LinkStatSyscall(void* context, uint64_t path, uint64_t status)
{
    const auto* process = static_cast<const ProcessRecord*>(context);
    const Memory::HeapObject<UserPath> path_text;
    const uint64_t copied = CopyPathFromUser(*process, path, path_text);
    if (copied != 0)
    {
        return copied;
    }
    const CallerView caller = TakeCaller(process);
    if (!caller.credentials)
    {
        return User::SyscallErrorNotPermitted;
    }
    User::FileStatus file_status = {};
    const uint64_t result = Files::LinkStat(path_text->resolved, &file_status, caller.Get());
    return User::IsSyscallError(result) ? result : CopyStatusToUser(*process, status, file_status);
}

struct PathText
{
    char text[User::MaximumPathLength];
};

uint64_t ReadLinkSyscall(void* context, uint64_t path, uint64_t buffer, uint64_t capacity)
{
    const auto* process = static_cast<const ProcessRecord*>(context);
    const Memory::HeapObject<UserPath> path_text;
    const Memory::HeapObject<PathText> target;
    const uint64_t copied = CopyPathFromUser(*process, path, path_text);
    if (copied != 0)
    {
        return copied;
    }
    if (!target)
    {
        return User::SyscallErrorNoMemory;
    }
    if (capacity == 0)
    {
        return User::SyscallErrorInvalidArgument;
    }
    const CallerView caller = TakeCaller(process);
    if (!caller.credentials)
    {
        return User::SyscallErrorNotPermitted;
    }
    const uint64_t length =
        Files::ReadLink(path_text->resolved, target->text, sizeof(target->text), caller.Get());
    if (User::IsSyscallError(length))
    {
        return length;
    }
    const uint64_t count = length < capacity ? length : capacity;
    return CopyToUser(*process, buffer, target->text, count) ? count : User::SyscallErrorBadAddress;
}

uint64_t SymbolicLinkSyscall(void* context, uint64_t target, uint64_t path)
{
    auto* process = static_cast<ProcessRecord*>(context);
    const Memory::HeapObject<PathText> target_text;
    const Memory::HeapObject<UserPath> path_text;
    if (!target_text)
    {
        return User::SyscallErrorNoMemory;
    }
    uint64_t copied =
        CopyStringFromUser(*process, target, target_text->text, sizeof(target_text->text));
    if (copied == User::SyscallErrorInvalidArgument)
    {
        copied = User::SyscallErrorNameTooLong;
    }
    if (copied == 0)
    {
        copied = CopyPathFromUser(*process, path, path_text);
    }
    if (copied != 0)
    {
        return copied;
    }
    const CallerView caller = TakeCaller(process);
    return caller.credentials
               ? Files::SymbolicLink(target_text->text, path_text->resolved, caller.Get())
               : User::SyscallErrorNotPermitted;
}

uint64_t LinkSyscall(void* context, uint64_t from, uint64_t to)
{
    auto* process = static_cast<ProcessRecord*>(context);
    const Memory::HeapObject<UserPath> from_text;
    const Memory::HeapObject<UserPath> to_text;
    uint64_t copied = CopyPathFromUser(*process, from, from_text);
    if (copied == 0)
    {
        copied = CopyPathFromUser(*process, to, to_text);
    }
    if (copied != 0)
    {
        return copied;
    }
    const CallerView caller = TakeCaller(process);
    return caller.credentials ? Files::Link(from_text->resolved, to_text->resolved, caller.Get())
                              : User::SyscallErrorNotPermitted;
}

uint64_t SyncSyscall(void* /*context*/)
{
    return Files::SyncAll();
}

// The caller's own cap on children. The rule, with its ceiling by Identity, is Security's; the
// decision is made on one snapshot. The cap reads as it is enforced, clamped to the ceiling.
uint64_t ChildLimits(ProcessRecord* process, uint64_t requested, uint64_t previous)
{
    User::ResourceLimits wanted = {};
    if (requested != 0 && !CopyFromUser(*process, requested, &wanted, sizeof(wanted)))
    {
        return User::SyscallErrorBadAddress;
    }
    if (previous != 0 && !UserRangeWritable(*process, previous, sizeof(User::ResourceLimits)))
    {
        return User::SyscallErrorBadAddress;
    }
    const Security::Snapshot credentials = TakeCredentials(process);
    if (!credentials)
    {
        return User::SyscallErrorNotPermitted;
    }
    const uint64_t refused = requested != 0 ? Security::CheckChildLimits(*credentials, wanted) : 0;
    User::ResourceLimits old = {};
    {
        Sync::SpinLockGuard guard(process_lock);
        old = {Security::EffectiveChildLimit(process->child_limit, *credentials),
               Security::ChildLimitCeiling(*credentials)};
        if (requested != 0 && refused == 0)
        {
            process->child_limit = static_cast<uint32_t>(wanted.current);
        }
    }
    if (previous != 0 && !CopyToUser(*process, previous, &old, sizeof(old)))
    {
        return User::SyscallErrorBadAddress;
    }
    return refused;
}

uint64_t ResourceLimitSyscall(void* context, uint64_t resource, uint64_t requested,
                              uint64_t previous)
{
    auto* process = static_cast<ProcessRecord*>(context);
    if (resource == User::ResourceChildren)
    {
        return ChildLimits(process, requested, previous);
    }
    if (resource != User::ResourceOpenFiles)
    {
        return User::SyscallErrorInvalidArgument;
    }
    User::ResourceLimits wanted = {};
    if (requested != 0 && !CopyFromUser(*process, requested, &wanted, sizeof(wanted)))
    {
        return User::SyscallErrorBadAddress;
    }
    if (previous != 0 && !UserRangeWritable(*process, previous, sizeof(User::ResourceLimits)))
    {
        return User::SyscallErrorBadAddress;
    }
    User::ResourceLimits old = {};
    const uint64_t result = Files::DescriptorLimits(
        &process->files, requested != 0 ? &wanted : nullptr, previous != 0 ? &old : nullptr);
    if (previous != 0 && !CopyToUser(*process, previous, &old, sizeof(old)))
    {
        return User::SyscallErrorBadAddress;
    }
    return result;
}

uint64_t ReportFramebufferInfo(const ProcessRecord& process, const void* owner, uint64_t argument)
{
    User::FramebufferInfo info = {};
    info.dropped_events = Console::DroppedEvents(owner);
    Console::DisplaySize(&info.width, &info.height);
    const uint32_t console = Console::IndexOf(ControllingTerminal(process).terminal);
    info.console = console == Console::Count ? 0 : console + 1;
    if (console == 0)
    {
        // A program on tty1 asking about the screen is the desktop starting (design 1.7, rule 7).
        Console::BootStage(BootPicture::Stage::Desktop);
    }
    return CopyToUser(process, argument, &info, sizeof(info)) ? 0 : User::SyscallErrorBadAddress;
}

uint64_t AcquireFramebuffer(const ProcessRecord& process, const void* owner, uint64_t argument)
{
    if ((argument & ~(User::FramebufferAcquireRawKeys | User::FramebufferAcquireKeepScreen)) != 0)
    {
        return User::SyscallErrorInvalidArgument;
    }
    Terminals::Terminal* terminal = ControllingTerminal(process).terminal;
    const uint32_t console = Console::IndexOf(terminal);
    if (terminal == nullptr || console == Console::Count)
    {
        return User::SyscallErrorNotTerminal;
    }
    const uint64_t access = CheckBackgroundAccess(process, terminal, User::SignalTerminalOutput);
    if (access != 0)
    {
        return access;
    }
    return Console::AcquireDisplay(console, owner, argument);
}

uint64_t ReportFramebufferModes(const ProcessRecord& process, uint64_t argument)
{
    User::FramebufferModes modes;
    Console::DisplayModes(&modes);
    return CopyToUser(process, argument, &modes, sizeof(modes)) ? 0 : User::SyscallErrorBadAddress;
}

uint64_t SetFramebufferMode(const ProcessRecord& process, const void* owner, uint64_t argument)
{
    User::FramebufferMode mode;
    if (!CopyFromUser(process, argument, &mode, sizeof(mode)))
    {
        return User::SyscallErrorBadAddress;
    }
    return Console::SetDisplayMode(owner, mode.width, mode.height);
}

struct RowSource
{
    const ProcessRecord* process;
    uint64_t address;
    size_t bytes;
};

bool CopyRowFromUser(void* context, uint8_t* destination)
{
    const auto* source = static_cast<const RowSource*>(context);
    return CopyFromUser(*source->process, source->address, destination, source->bytes);
}

// Every visible row's pages are checked before the first one is drawn.
uint64_t PresentFramebuffer(const ProcessRecord& process, const void* owner, uint64_t argument)
{
    User::FramebufferPresentRequest request;
    if (!CopyFromUser(process, argument, &request, sizeof(request)))
    {
        return User::SyscallErrorBadAddress;
    }
    uint32_t screen_width;
    uint32_t screen_height;
    Console::DisplaySize(&screen_width, &screen_height);
    GraphicsMode::Clipped clipped;
    const uint64_t clip = GraphicsMode::Clip(request, screen_width, screen_height, &clipped);
    if (clip != 0)
    {
        return clip;
    }
    if (!Console::OwnsDisplay(owner))
    {
        return User::SyscallErrorInvalidArgument;
    }
    if (clipped.width == 0 || clipped.height == 0)
    {
        return 0;
    }
    constexpr uint64_t PixelSize = sizeof(uint32_t);
    const uint64_t row_bytes = static_cast<uint64_t>(clipped.width) * PixelSize;
    const auto row_address = [&](uint32_t row) -> uint64_t
    {
        const uint64_t offset =
            (clipped.source_offset + static_cast<uint64_t>(row) * request.stride) * PixelSize;
        return request.pixels > UINT64_MAX - offset ? 0 : request.pixels + offset;
    };
    for (uint32_t row = 0; row < clipped.height; ++row)
    {
        const uint64_t address = row_address(row);
        if (address == 0 || !UserRangeReadable(process, address, row_bytes))
        {
            return User::SyscallErrorBadAddress;
        }
    }
    if (Console::DirectPresentSupported())
    {
        for (uint32_t row = 0; row < clipped.height; ++row)
        {
            RowSource source = {&process, row_address(row), static_cast<size_t>(row_bytes)};
            switch (Console::PresentRowDirect(owner, clipped.screen_x, clipped.screen_y + row,
                                              clipped.width, CopyRowFromUser, &source))
            {
            case Console::DirectPresent::Presented:
                break;
            case Console::DirectPresent::FillFailed:
                return User::SyscallErrorBadAddress;
            default:
                return User::SyscallErrorInvalidArgument;
            }
        }
        return 0;
    }
    auto* bounce = static_cast<uint32_t*>(Memory::Allocate(screen_width * PixelSize));
    if (bounce == nullptr)
    {
        return User::SyscallErrorNoMemory;
    }
    uint64_t result = 0;
    for (uint32_t row = 0; row < clipped.height && result == 0; ++row)
    {
        if (!CopyFromUser(process, row_address(row), bounce, row_bytes))
        {
            result = User::SyscallErrorBadAddress;
        }
        else if (!Console::PresentRow(owner, clipped.screen_x, clipped.screen_y + row, bounce,
                                      clipped.width))
        {
            result = User::SyscallErrorInvalidArgument;
        }
    }
    Memory::Deallocate(bounce);
    return result;
}

uint64_t DeviceControlSyscall(void* context, uint64_t descriptor, uint64_t request,
                              uint64_t argument)
{
    auto* process = static_cast<ProcessRecord*>(context);
    if ((request & ~0xFFULL) == (User::AudioGetInfo & ~0xFFULL))
    {
        User::AudioInfo info = {};
        const uint64_t result = Files::AudioControl(&process->files, descriptor, request, argument,
                                                    &info, CallerInterrupted);
        if (request != User::AudioGetInfo || User::IsSyscallError(result))
        {
            return result;
        }
        return CopyToUser(*process, argument, &info, sizeof(info)) ? 0
                                                                   : User::SyscallErrorBadAddress;
    }
    FramebufferHold hold;
    const uint64_t held = Files::HoldFramebuffer(&process->files, descriptor, &hold.owner);
    if (held != 0)
    {
        return held;
    }
    switch (request)
    {
    case User::FramebufferGetInfo:
        return ReportFramebufferInfo(*process, hold.owner, argument);
    case User::FramebufferAcquire:
        return AcquireFramebuffer(*process, hold.owner, argument);
    case User::FramebufferPresent:
        return PresentFramebuffer(*process, hold.owner, argument);
    case User::FramebufferGetModes:
        return ReportFramebufferModes(*process, argument);
    case User::FramebufferSetMode:
        return SetFramebufferMode(*process, hold.owner, argument);
    case User::FramebufferRelease:
        return argument != 0 ? User::SyscallErrorInvalidArgument
                             : Console::ReleaseDisplay(hold.owner);
    default:
        return User::SyscallErrorInvalidArgument;
    }
}

uint64_t ResolvePathSyscall(void* context, uint64_t path, uint64_t buffer, uint64_t capacity)
{
    const auto* process = static_cast<const ProcessRecord*>(context);
    const Memory::HeapObject<UserPath> path_text;
    const Memory::HeapObject<PathText> result;
    const uint64_t copied = CopyPathFromUser(*process, path, path_text);
    if (copied != 0)
    {
        return copied;
    }
    if (!result)
    {
        return User::SyscallErrorNoMemory;
    }
    const CallerView caller = TakeCaller(process);
    if (!caller.credentials)
    {
        return User::SyscallErrorNotPermitted;
    }
    const uint64_t length =
        Files::ResolvePath(path_text->resolved, result->text, sizeof(result->text), caller.Get());
    if (User::IsSyscallError(length))
    {
        return length;
    }
    if (capacity <= length)
    {
        return User::SyscallErrorRange;
    }
    return CopyToUser(*process, buffer, result->text, length + 1) ? length
                                                                  : User::SyscallErrorBadAddress;
}

uint64_t StatDescriptorSyscall(void* context, uint64_t descriptor, uint64_t status)
{
    auto* process = static_cast<ProcessRecord*>(context);
    User::FileStatus file_status = {};
    const uint64_t result = Files::StatDescriptor(&process->files, descriptor, &file_status);
    return User::IsSyscallError(result) ? result : CopyStatusToUser(*process, status, file_status);
}

uint64_t ProcessIdSyscall(void* context)
{
    return static_cast<const ProcessRecord*>(context)->id;
}

uint64_t ParentProcessIdSyscall(void* context)
{
    // A parent that exits hands its children to init from another CPU.
    Sync::SpinLockGuard guard(process_lock);
    return static_cast<const ProcessRecord*>(context)->parent;
}

constexpr Syscall::Handlers ProcessSyscallHandlers = {
    .write_character = WriteCharacterSyscall,
    .rights = RightsSyscall,
    .read_line = ReadLineSyscall,
    .spawn = SpawnSyscall,
    .wait = WaitSyscall,
    .read_clock = ReadClockSyscall,
    .extend_heap = ExtendHeapSyscall,
    .sleep = SleepSyscall,
    .read_uptime = ReadUptimeSyscall,
    .get_random = GetRandomSyscall,
    .current_cpu = CurrentCpuSyscall,
    .open = OpenSyscall,
    .read = ReadSyscall,
    .write = WriteSyscall,
    .close = CloseSyscall,
    .seek = SeekSyscall,
    .remove = RemoveSyscall,
    .read_directory = ReadDirectorySyscall,
    .read_directory_entries = ReadDirectoryEntriesSyscall,
    .make_directory = MakeDirectorySyscall,
    .remove_directory = RemoveDirectorySyscall,
    .change_directory = ChangeDirectorySyscall,
    .current_directory = CurrentDirectorySyscall,
    .shutdown = ShutdownSyscall,
    .stat = StatSyscall,
    .stat_descriptor = StatDescriptorSyscall,
    .process_id = ProcessIdSyscall,
    .parent_process_id = ParentProcessIdSyscall,
    .duplicate = DuplicateSyscall,
    .descriptor_flags = DescriptorFlagsSyscall,
    .pipe = PipeSyscall,
    .process_group = ProcessGroupSyscall,
    .foreground_group = ForegroundGroupSyscall,
    .kill = KillSyscall,
    .signal_action = SignalActionSyscall,
    .signal_mask = SignalMaskSyscall,
    .pause = PauseSyscall,
    .terminal_size = TerminalSizeSyscall,
    .terminal_mode = TerminalModeSyscall,
    .thread_create = ThreadCreateSyscall,
    .thread_join = ThreadJoinSyscall,
    .thread_id = ThreadIdSyscall,
    .futex_wait = FutexWaitSyscall,
    .futex_wake = FutexWakeSyscall,
    .thread_detach = ThreadDetachSyscall,
    .rename = RenameSyscall,
    .socket = SocketSyscall,
    .bind = BindSyscall,
    .send_to = SendToSyscall,
    .receive_from = ReceiveFromSyscall,
    .set_socket_option = SetSocketOptionSyscall,
    .network_settings = NetworkSettingsSyscall,
    .connect = ConnectSyscall,
    .listen = ListenSyscall,
    .accept = AcceptSyscall,
    .shutdown_socket = ShutdownSocketSyscall,
    .socket_name = SocketNameSyscall,
    .poll = PollSyscall,
    .set_clock = SetClockSyscall,
    .file_status_flags = FileStatusFlagsSyscall,
    .get_socket_option = GetSocketOptionSyscall,
    .create_session = CreateSessionSyscall,
    .session_id = SessionIdSyscall,
    .terminal_control = TerminalControlSyscall,
    .mount = MountSyscall,
    .unmount = UnmountSyscall,
    .link_stat = LinkStatSyscall,
    .read_link = ReadLinkSyscall,
    .symbolic_link = SymbolicLinkSyscall,
    .link = LinkSyscall,
    .resolve_path = ResolvePathSyscall,
    .sync = SyncSyscall,
    .resource_limit = ResourceLimitSyscall,
    .device_control = DeviceControlSyscall,
    .eject = EjectSyscall,
    .read_monotonic = ReadMonotonicSyscall,
    .memory_map = MemoryMapSyscall,
    .memory_unmap = MemoryUnmapSyscall,
    .memory_object_create = MemoryObjectCreateSyscall,
    .truncate = TruncateSyscall,
    .socket_pair = SocketPairSyscall,
    .send_message = SendMessageSyscall,
    .receive_message = ReceiveMessageSyscall,
    .credentials = CredentialsSyscall,
    .restrict_rights = RestrictSyscall,
    .set_user_ids = SetUserIdsSyscall,
    .set_group_ids = SetGroupIdsSyscall,
    .spawn_with = SpawnWithSyscall,
    .change_mode = ChangeModeSyscall,
    .change_owner = ChangeOwnerSyscall,
    .file_change_mode = FileChangeModeSyscall,
    .file_change_owner = FileChangeOwnerSyscall,
    .set_file_times = SetFileTimesSyscall,
    .file_set_file_times = FileSetFileTimesSyscall,
    .set_file_mask = SetFileMaskSyscall,
    .access = AccessSyscall,
    .trace = TraceSyscall,
};

// A process started with SpawnTraced stops, reported to its parent, before its first instruction.
void HoldTracedStart(ProcessRecord* process)
{
    {
        Sync::SpinLockGuard guard(process_lock);
        if (!process->trace_start)
        {
            return;
        }
        process->trace_start = false;
        SetStoppedLocked(process, true);
        process->stop_signal = User::SignalTrap;
        process->stop_thread = 1;
        ReportToParentLocked(process, Report::Stopped);
    }
    HoldWhileStopped(&process->program.execution_context, nullptr);
}

// Children never outlive their parent: an exiting process stops and reaps any still running.
uint64_t RunProcess(void* context)
{
    auto* process = static_cast<ProcessRecord*>(context);
    HoldTracedStart(process);
    const uint64_t main_status = RunUserProgram(&process->program);
    // After pthread_exit in the main thread, the process lives on until its last thread ends.
    if (!process->program.execution_context.thread_exit_only)
    {
        ExitProcess(process, main_status);
    }
    WaitForThreads(process);
    Memory::ReleaseMappings(process->program);
    uint64_t exit_status;
    {
        // A signal from another process may be ending this one at the same time.
        Sync::SpinLockGuard guard(process_lock);
        exit_status = process->exiting ? process->exit_status : 0;
        process->exit_status = exit_status;
    }
    Files::CloseAll(&process->files);
    for (uint32_t console = 0; console < Console::Count; ++console)
    {
        Console::Terminal(console)->ReleaseSettings(process->id);
    }
    PseudoTerminals::ReleaseSettings(process->id);
    {
        // A tracee that is not a child has no parent to kill it with this process.
        Sync::SpinLockGuard guard(process_lock);
        for (ProcessRecord* candidate = process_list; candidate != nullptr;
             candidate = candidate->next)
        {
            if (candidate->tracer == process->id && candidate->parent != process->id)
            {
                candidate->tracer = 0;
                if (candidate->stopped)
                {
                    SetStoppedLocked(candidate, false);
                    Scheduler::WakeAll(candidate->resumed);
                }
            }
        }
    }
    for (;;)
    {
        ProcessId child = 0;
        {
            Sync::SpinLockGuard guard(process_lock);
            // A child may itself be waiting for its own children, so stop the whole subtree.
            for (ProcessRecord* candidate = process_list; candidate != nullptr;
                 candidate = candidate->next)
            {
                if (candidate != process && candidate->task != 0 &&
                    DescendsFromLocked(candidate, process->id))
                {
                    RequestKillLocked(candidate);
                    if (candidate->parent == process->id)
                    {
                        child = candidate->id;
                    }
                }
            }
        }
        if (child == 0 || !Wait(child, nullptr))
        {
            break;
        }
    }
    ReleaseSession(*process);
    Console::EndSwitchHold(process);
    {
        Sync::SpinLockGuard guard(process_lock);
        ProcessRecord* parent = FindProcessLocked(process->parent);
        if (parent != nullptr)
        {
            SendSignalLocked(parent, User::SignalChild);
        }
    }
    return exit_status;
}

uint64_t TicksToMilliseconds(uint64_t ticks)
{
    const uint64_t ticks_per_second = Time::TicksPerSecond();
    return ticks_per_second == 0 ? 0 : ticks * 1000 / ticks_per_second;
}

// Processes are listed by ascending ID.
bool ProcessFrom(uint64_t minimum_id, uint64_t* process_id)
{
    Sync::SpinLockGuard guard(process_lock);
    bool found = false;
    for (const ProcessRecord* process = process_list; process != nullptr; process = process->next)
    {
        if (process->id >= minimum_id && (!found || process->id < *process_id))
        {
            *process_id = process->id;
            found = true;
        }
    }
    return found;
}

bool ProcessAt(uint32_t index, uint64_t* process_id)
{
    Sync::SpinLockGuard guard(process_lock);
    for (const ProcessRecord* process = process_list; process != nullptr; process = process->next)
    {
        uint32_t smaller = 0;
        for (const ProcessRecord* other = process_list; other != nullptr; other = other->next)
        {
            smaller += other->id < process->id ? 1 : 0;
        }
        if (smaller == index)
        {
            *process_id = process->id;
            return true;
        }
    }
    return false;
}

char StateLetter(Scheduler::TaskState state)
{
    switch (state)
    {
    case Scheduler::TaskState::Ready:
    case Scheduler::TaskState::Running:
        return 'R';
    case Scheduler::TaskState::Blocked:
    case Scheduler::TaskState::Sleeping:
        return 'S';
    default:
        return 'Z';
    }
}

bool DescribeProcess(uint64_t process_id, Procfs::ProcessStatus* status)
{
    // Before the spinlock, which a task may not sleep under; Files takes it before process_lock
    // too.
    Sync::MutexGuard table_guard(Files::table_lock);
    Sync::SpinLockGuard guard(process_lock);
    ProcessRecord* process = FindProcessLocked(process_id);
    if (process == nullptr)
    {
        return false;
    }
    uint32_t length = 0;
    for (; process->name[length] != '\0' && length < sizeof(status->name) - 1; ++length)
    {
        status->name[length] = process->name[length];
    }
    status->name[length] = '\0';
    // A process whose main thread used pthread_exit shows the state of a thread still running.
    Scheduler::TaskState state = Scheduler::GetState(process->task);
    status->threads = state != Scheduler::TaskState::Complete ? 1 : 0;
    uint64_t run_ticks = 0;
    uint32_t last_cpu = 0;
    Scheduler::GetUsage(process->task, &run_ticks, &last_cpu);
    for (const ThreadRecord& thread : process->threads)
    {
        uint64_t thread_ticks = 0;
        uint32_t thread_cpu = 0;
        if (thread.task == 0 || !Scheduler::GetUsage(thread.task, &thread_ticks, &thread_cpu))
        {
            continue;
        }
        run_ticks += thread_ticks;
        const Scheduler::TaskState thread_state = Scheduler::GetState(thread.task);
        if (thread_state != Scheduler::TaskState::Complete)
        {
            ++status->threads;
            if (state == Scheduler::TaskState::Complete)
            {
                state = thread_state;
                last_cpu = thread_cpu;
            }
        }
    }
    status->state =
        process->stopped && state != Scheduler::TaskState::Complete ? 'T' : StateLetter(state);
    status->process_id = process->id;
    status->parent_id = process->parent;
    status->group = process->group;
    {
        Sync::SpinLockGuard memory_guard(process->program.memory_lock);
        status->pages = process->program.mapped_page_count;
        status->peak_pages = process->program.peak_page_count;
        status->object_pages = process->program.object_pages;
    }
    status->page_limit = process->program.page_limit;
    status->open_files = Files::CountOpenLocked(&process->files);
    status->cpu_milliseconds = TicksToMilliseconds(run_ticks);
    status->last_cpu = last_cpu;
    status->start_milliseconds = TicksToMilliseconds(process->start_tick);
    // Peek is valid under process_lock; nothing here keeps the pointer.
    if (const Security::Credentials* credentials = process->credentials.Peek())
    {
        Procfs::SetCredentials(status, *credentials);
    }
    status->view_origin = process->view_origin;
    return true;
}

bool DescribeView(uint64_t process_id, char* buffer, size_t capacity)
{
    Sync::SpinLockGuard guard(process_lock);
    const ProcessRecord* process = FindProcessLocked(process_id);
    if (process == nullptr)
    {
        return false;
    }
    buffer[0] = '\0';
    if (const Security::Credentials* credentials = process->credentials.Peek();
        credentials != nullptr && credentials->view != nullptr)
    {
        buffer[Security::FormatView(credentials->view, buffer, capacity - 1)] = '\0';
    }
    return true;
}

// The image, the heap, the regions and the stacks in use, from low to high addresses.
bool DescribeMaps(uint64_t process_id, Procfs::MapEntry* entries, uint32_t capacity,
                  uint32_t* count)
{
    Sync::SpinLockGuard guard(process_lock);
    ProcessRecord* process = FindProcessLocked(process_id);
    if (process == nullptr)
    {
        return false;
    }
    UserProgram& program = process->program;
    Sync::SpinLockGuard memory_guard(program.memory_lock);
    uint32_t used = 0;
    const auto add = [&](uint64_t start, uint64_t end, Procfs::MapKind kind, bool writable,
                         bool executable, uint64_t object_pages)
    {
        if (used < capacity && start < end)
        {
            entries[used++] = {start, end, object_pages, kind, writable, executable};
        }
    };
    add(program.image_start, program.image_end, Procfs::MapKind::Image, program.image_writable,
        program.image_executable, 0);
    const uint64_t heap_end = (program.heap_break + Memory::PageSize - 1) & ~(Memory::PageSize - 1);
    add(program.heap_start, heap_end, Procfs::MapKind::Heap, true, false, 0);
    for (uint32_t index = 0; index < program.regions.Count(); ++index)
    {
        const Memory::MappedRegion& region = program.regions.At(index);
        const bool object = region.kind == Memory::RegionKind::Object;
        add(region.start, region.start + region.pages * Memory::PageSize,
            object ? Procfs::MapKind::Object : Procfs::MapKind::Anonymous,
            (static_cast<uint8_t>(region.protection) &
             static_cast<uint8_t>(Memory::PageFlags::Write)) != 0,
            (static_cast<uint8_t>(region.protection) &
             static_cast<uint8_t>(Memory::PageFlags::Execute)) != 0,
            object ? Memory::ObjectPages(region.object) : 0);
    }
    for (uint32_t slot = User::MaximumThreads; slot-- > 0;)
    {
        if ((program.stack_slots & (1U << slot)) != 0)
        {
            const uint64_t top =
                ThreadStacks::Top(program.layout.stack_top, UserStackRegionPages, slot);
            add(top - (UserStackRegionPages - 1) * Memory::PageSize, top, Procfs::MapKind::Stack,
                true, false, 0);
        }
    }
    *count = used;
    return true;
}

static_assert(Cpu::MaximumCpus <= Procfs::MaximumCpus, "/proc/stat reports every CPU");
static_assert(KernelLog::Capacity + 1 == Procfs::MaximumKernelLogFileSize,
              "/proc/kmsg holds the whole ring");

void DescribeSystem(Procfs::SystemStatus* status)
{
    status->uptime_milliseconds = TicksToMilliseconds(Time::TickCount());
    status->cpu_count = Smp::OnlineCpuCount();
    for (uint32_t cpu = 0; cpu < Procfs::MaximumCpus; ++cpu)
    {
        status->busy_milliseconds[cpu] =
            cpu < Cpu::MaximumCpus ? TicksToMilliseconds(Scheduler::BusyTickCount(cpu)) : 0;
    }
    status->credential_objects = Security::LiveCount();
}

// Owners of memory objects are named by process ID, which next_process_id only raises, so a
// process that was reaped is not found and a new one never takes its place. Memory::SizeObject
// calls them with no lock of its own held; they take process_lock and then memory_lock, their usual
// order.
bool ChargeObjectPages(uint64_t owner, uint64_t pages, Accounts::Payer* payer)
{
    Sync::SpinLockGuard guard(process_lock);
    ProcessRecord* process = FindProcessLocked(owner);
    if (process == nullptr)
    {
        return false;
    }
    UserProgram& program = process->program;
    Sync::SpinLockGuard memory_guard(program.memory_lock);
    if (pages > program.page_limit || program.object_pages + pages > program.page_limit ||
        !Accounts::Charge(program.payer, Accounts::Resource::UserPages, pages))
    {
        return false;
    }
    program.object_pages += static_cast<uint32_t>(pages);
    *payer = program.payer;
    return true;
}

// The account gets its pages back from the object's own payer even when the owner is gone.
void UnchargeObjectPages(uint64_t owner, uint64_t pages, const Accounts::Payer& payer)
{
    Accounts::Uncharge(payer, Accounts::Resource::UserPages, pages);
    Sync::SpinLockGuard guard(process_lock);
    ProcessRecord* process = FindProcessLocked(owner);
    if (process == nullptr)
    {
        return;
    }
    UserProgram& program = process->program;
    Sync::SpinLockGuard memory_guard(program.memory_lock);
    program.object_pages -= static_cast<uint32_t>(pages);
}

void DescribeMemory(Procfs::MemoryStatus* status)
{
    Memory::PageAllocatorStats stats = {};
    Memory::GetPageAllocatorStats(&stats);
    status->shared_bytes = Memory::SharedObjectPages() * Memory::PageSize;
    status->total_bytes = stats.total_frames * Memory::PageSize;
    status->free_bytes = stats.free_frames * Memory::PageSize;
    status->kernel_heap_bytes = Memory::HeapMappedBytes();
    status->tmp_bytes = Tmpfs::UsedBytes();
    status->cached_bytes = BlockDevice::CachedBytes();
}

} // namespace

UserLayout DefaultUserLayout()
{
    return {DefaultImageBase, UserStackTop, ArgumentsAddress, 0, MapWindowBase};
}

UserLayout RandomUserLayout()
{
    // Keep every thread's stack region inside the window and leave room for the guard and
    // arguments pages above the stack top.
    constexpr uint64_t SlotCount = RandomStackWindowPages - UserStackPages - 1 - ArgumentsPages;
    const uint64_t stack_top =
        RandomStackWindowBase + (UserStackPages + Random::Next() % SlotCount) * Memory::PageSize;
    const uint64_t image_base =
        RandomImageWindowBase + (Random::Next() % RandomImageWindowPages) * Memory::PageSize;
    const uint64_t heap_offset = Random::Next() % RandomHeapOffsetPages;
    const uint64_t map_base = MapWindowBase + (Random::Next() % MapRandomPages) * Memory::PageSize;
    return {image_base, stack_top, stack_top + Memory::PageSize, heap_offset, map_base};
}

void Initialize(uint64_t offset)
{
    Perf::process_name = [](const void* process)
    { return static_cast<const ProcessRecord*>(process)->name; };
    Procfs::SetSource({ProcessAt,
                       DescribeProcess,
                       DescribeMemory,
                       DescribeSystem,
                       VFS::DescribeMount,
                       Usb::FormatDevices,
                       KernelLog::Snapshot,
                       Storage::FormatPartitions,
                       DescribeMaps,
                       ProcessFrom,
                       VFS::DescribeVolume,
                       Storage::FormatDiskStats,
                       Network::FormatInterfaceStats,
                       DescribeView,
                       Accounts::Format,
                       Power::FormatEvents,
                       Arch::Power::FirmwareTables,
                       Arch::Power::FormatBattery,
                       Perf::Format,
                       Random::Describe,
                       Time::DescribeWallClock,
                       CrashLog::Format});
#ifdef FEATHEROS_PROBE
    Procfs::SetRequestHandler(Network::Device::Debug);
#endif
    Terminals::SetProcessHooks({InterruptGroup, CallerInterrupted, SignalGroup, HangUpSession});
    Memory::SetObjectOwnerHooks({ChargeObjectPages, UnchargeObjectPages});
    hhdm_offset = offset;
    Sync::SpinLockGuard guard(process_lock);
    process_list = nullptr;
    next_process_id = 1;
    for (uint32_t console = 0; console < Console::Count; ++console)
    {
        Console::Terminal(console)->SetForegroundGroup(0);
    }
}

// Nothing else can see the program yet.
void InitializeUserProgram(UserProgram* program) NO_THREAD_SAFETY_ANALYSIS
{
    program->address_space.root_physical_address = 0;
    program->mapped_page_count = 0;
    program->peak_page_count = 0;
    program->object_pages = 0;
    program->table_pages = 0;
    program->page_limit = User::DefaultPageLimit;
    program->stack_slots = 1;
    program->tls_template = 0;
    program->tls_file_size = 0;
    program->tls_memory_size = 0;
    program->tls_alignment = 1;
    program->entry_point = 0;
    program->stack_pointer = 0;
    program->argument_pointer = 0;
    program->heap_start = 0;
    program->heap_break = 0;
    program->image_start = 0;
    program->image_end = 0;
    program->image_writable = false;
    program->image_executable = false;
    program->regions = {};
    program->lazy = nullptr;
    program->unflushed_unmaps = 0;
    program->layout = DefaultUserLayout();
    program->execution_context.address_space_root_physical_address = 0;
    program->execution_context.kernel_stack_pointer = 0;
    program->execution_context.previous_kernel_stack_pointer = 0;
    program->execution_context.exit_status = User::ExitStatusFault;
    program->execution_context.active = false;
    program->execution_context.exit_requested = false;
    program->execution_context.preemption_enabled = false;
    program->execution_context.syscall_handlers = nullptr;
    program->execution_context.syscall_context = nullptr;
    program->execution_context.program = program;
    program->execution_context.thread_id = 1;
    program->execution_context.thread_exit_only = false;
    program->execution_context.thread_pointer = 0;
    program->execution_context.stopped = false;
    program->execution_context.restart_argument = 0;
    Signals::Reset(&program->execution_context.signals);
}

bool LoadUserProgram(const ELF::Image& image, const ELF::Source& source,
                     const User::ProgramArguments& arguments, UserProgram* program)
{
    if (program == nullptr)
    {
        return false;
    }
    program->execution_context.preemption_enabled = arguments.user_preemption_test != 0;
    const bool loaded = MapProgramPages(image, source, arguments, program);
    // Loading may run inside a syscall, so restore the caller's address space, not the kernel's.
    Scheduler::ActivateCurrentAddressSpace();
    return loaded;
}

bool HandleUserPageFault(UserExecutionContext* context, uint64_t fault_address)
{
    if (context == nullptr || context->program == nullptr)
    {
        return false;
    }
    const uint64_t start = Perf::Now();
    auto* program = static_cast<UserProgram*>(context->program);
    bool grown;
    {
        Sync::SpinLockGuard guard(program->memory_lock);
        grown = GrowStackLocked(program, fault_address);
    }
    grown = grown || PopulateLazyPage(program, fault_address);
    Perf::Add(Perf::Event::PageFault, start);
    return grown;
}

void SampleUser(UserExecutionContext* context, uint64_t pc, uint64_t frame_pointer)
{
    Perf::user_samples.fetch_add(1, std::memory_order_relaxed);
    if (context == nullptr || context->program == nullptr)
    {
        return;
    }
    auto* program = static_cast<UserProgram*>(context->program);
    const uint64_t pages = (program->image_end - program->image_start) / Memory::PageSize;
    const uint64_t bias = program->layout.image_base;
    if (pc >= bias && pc < program->image_end)
    {
        Perf::Sample(pages != 0 ? pages : 1, pc - bias);
    }
    const ProcessId target = profile_target.load(std::memory_order_acquire);
    const auto* process = static_cast<const ProcessRecord*>(context->syscall_context);
    if (target == 0 || process == nullptr || process->id != target)
    {
        return;
    }
    uint64_t frames[User::ProfileMaximumFrames];
    uint32_t depth = 0;
    frames[depth++] = pc;
    // An interrupt cannot wait for the memory lock: its holder may be the code it interrupted.
    if (program->memory_lock.TryLock())
    {
        while (depth < User::ProfileMaximumFrames && frame_pointer != 0)
        {
            uint64_t pair[2];
            if (!ReadUserWordsLocked(program, frame_pointer, pair) || pair[1] == 0)
            {
                break;
            }
            frames[depth++] = pair[1];
            if (pair[0] <= frame_pointer)
            {
                break;
            }
            frame_pointer = pair[0];
        }
        program->memory_lock.Unlock();
    }
    const uint64_t sequence = profile_head.fetch_add(1, std::memory_order_relaxed) + 1;
    User::ProfileRecord& slot = profile_ring[(sequence - 1) % ProfileRingSize];
    __atomic_store_n(&slot.sequence, 0, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    slot.ticks = Perf::Now();
    slot.process = static_cast<uint32_t>(target);
    slot.thread = static_cast<uint32_t>(Scheduler::CurrentTaskId());
    slot.depth = depth;
    slot.reserved = 0;
    for (uint32_t index = 0; index < depth; ++index)
    {
        slot.frames[index] = frames[index];
    }
    __atomic_store_n(&slot.sequence, sequence, __ATOMIC_RELEASE);
}

uint64_t UserImageBase(const UserExecutionContext* context)
{
    if (context == nullptr || context->program == nullptr)
    {
        return 0;
    }
    return static_cast<const UserProgram*>(context->program)->layout.image_base;
}

bool DescribeUserProcess(const UserExecutionContext* context, uint64_t* process_id, char* name,
                         size_t capacity)
{
    const auto* process =
        context == nullptr ? nullptr : static_cast<const ProcessRecord*>(context->syscall_context);
    if (process == nullptr || capacity == 0)
    {
        return false;
    }
    *process_id = process->id;
    size_t length = 0;
    for (; length + 1 < capacity && process->name[length] != '\0'; ++length)
    {
        name[length] = process->name[length];
    }
    name[length] = '\0';
    return true;
}

bool CopyToCurrentUser(UserExecutionContext* context, uint64_t address, const void* source,
                       size_t size)
{
    auto* process = static_cast<ProcessRecord*>(context->syscall_context);
    if (process == nullptr || size == 0 || address > UINT64_MAX - size)
    {
        return false;
    }
    // A frame below the stack pointer may reach pages the stack has not touched yet.
    for (uint64_t page = address & ~(Memory::PageSize - 1); page < address + size;
         page += Memory::PageSize)
    {
        uint64_t physical_address;
        bool writable;
        if (!Memory::TranslateUserPage(process->program.address_space, page, &physical_address,
                                       &writable) &&
            !HandleUserPageFault(context, page))
        {
            return false;
        }
    }
    return CopyToUser(*process, address, source, size);
}

bool CopyFromCurrentUser(UserExecutionContext* context, uint64_t address, void* destination,
                         size_t size)
{
    const auto* process = static_cast<const ProcessRecord*>(context->syscall_context);
    return process != nullptr && CopyFromUser(*process, address, destination, size);
}

uint64_t RunUserProgram(void* context)
{
    auto* program = static_cast<UserProgram*>(context);
    if (program == nullptr)
    {
        return User::ExitStatusFault;
    }
    RunInUserMode(program, program->entry_point, program->stack_pointer, program->argument_pointer,
                  &program->execution_context);
    return program->execution_context.exit_status;
}

namespace
{

// Spawn's buffers, which together would take a fifth of a kernel stack.
struct SpawnBuffers
{
    User::ProgramArguments arguments;
    char working_directory[User::MaximumPathLength];
    char path[Path::MaximumLength];
};

// The child's credentials from the parent's snapshot, by the rule of the kind of spawn. Started
// means `child` holds them. The kernel's own object is the child of a parent that is 0; a parent
// that is gone gives no rights to pass on, so nothing starts.
SpawnStatus DeriveChild(const Security::Snapshot& parent_credentials, ProcessId parent,
                        SpawnOptions* options, Security::Snapshot* child)
{
    if (parent == 0)
    {
        *child = Security::Snapshot(Security::Acquire(&Security::Kernel));
        return SpawnStatus::Started;
    }
    if (!parent_credentials)
    {
        return SpawnStatus::NoResources;
    }
    if (options != nullptr)
    {
        const uint64_t allowed =
            Security::CheckPageLimit(*parent_credentials, options->request.page_limit);
        if (allowed != 0)
        {
            options->error = allowed;
            return SpawnStatus::Refused;
        }
    }
    const Security::Derived derived = Security::DeriveForChild(
        *parent_credentials, options != nullptr ? &options->request.choice : nullptr);
    *child = Security::Snapshot(derived.credentials);
    if (*child)
    {
        return SpawnStatus::Started;
    }
    if (options == nullptr)
    {
        return SpawnStatus::NoResources;
    }
    options->error = derived.error;
    return SpawnStatus::Refused;
}

// What the program's set-ID bits make of `derived`, by Security::WithBits alone: the one object the
// child is linked with, and whether everything a set-ID program must not inherit is reset (5.9).
SpawnStatus ApplyBits(const Security::Snapshot& derived, const Security::ProgramNode& node,
                      const SpawnOptions* options, Security::Snapshot* child, bool* reset)
{
    const bool chosen = options != nullptr &&
                        (options->request.choice.set_identity ||
                         options->request.choice.set_rights || options->request.choice.set_view);
    const Security::SetIdResult result = Security::WithBits(*derived, node, chosen);
    *child = Security::Snapshot(result.derived.credentials);
    *reset = result.reset;
    return *child ? SpawnStatus::Started : SpawnStatus::NoResources;
}

// Charged to the real user the child starts with, for its whole life. A child that uid 0 starts
// for another user through SpawnWith is helped; its own children are not.
Accounts::Payer PayerFor(const Security::Credentials& child, const Security::Credentials* parent,
                         bool spawn_with)
{
    return {child.real_user, child.view != nullptr,
            spawn_with && parent != nullptr && parent->user == 0 && child.real_user != 0};
}

} // namespace

SpawnStatus Spawn(const char* command_line, const char* environment, ProcessId parent,
                  uint64_t flags, ProcessId* process_id, SpawnOptions* options)
{
    if (command_line == nullptr || process_id == nullptr)
    {
        return SpawnStatus::InvalidArguments;
    }
    // Only a shortcut: it keeps a refused start off the disk. The test that counts is the one
    // that publishes the record.
    {
        Sync::SpinLockGuard guard(process_lock);
        if (shutting_down)
        {
            return SpawnStatus::ShuttingDown;
        }
    }
    const Memory::HeapObject<SpawnBuffers> buffers;
    if (!buffers)
    {
        return SpawnStatus::NoResources;
    }
    User::ProgramArguments& arguments = buffers->arguments;
    // The arguments block holds pointers into itself, so its address is chosen first.
    const UserLayout layout = RandomUserLayout();
    if (!BuildProgramArguments(command_line, layout.arguments_address, &arguments) ||
        !CopyEnvironment(environment, User::MaximumEnvironmentSize, &arguments))
    {
        return SpawnStatus::InvalidArguments;
    }
    if (arguments.argument_count == 0)
    {
        return SpawnStatus::NotFound;
    }
    // The first argument, without the quotes that may group a path with spaces.
    const char* program = arguments.argument_storage;
    // Destroyed after every lock of this function is released, on each way out (I19).
    Security::Snapshot parent_credentials;
    Security::Snapshot child_credentials;
    {
        char (&parent_directory)[User::MaximumPathLength] = buffers->working_directory;
        parent_directory[0] = '/';
        Sync::SpinLockGuard guard(process_lock);
        const ProcessRecord* parent_record = FindProcessLocked(parent);
        if (parent_record != nullptr)
        {
            parent_credentials = parent_record->credentials.Take();
        }
        for (size_t index = 0; parent_record != nullptr && index < sizeof(parent_directory);
             ++index)
        {
            parent_directory[index] = parent_record->working_directory[index];
            if (parent_directory[index] == '\0')
            {
                break;
            }
        }
    }
    // Before the disk is touched, so a refused identity or right reveals nothing about the file.
    // The requested working directory is searched as the child, with what Derive gave it, so no
    // process is made for a place the child could not go itself.
    {
        const SpawnStatus derived =
            DeriveChild(parent_credentials, parent, options, &child_credentials);
        if (derived != SpawnStatus::Started)
        {
            return derived;
        }
        // A 33rd user is refused before the disk is read; Charge below decides again at the link.
        if (!Accounts::Open(child_credentials->real_user))
        {
            return SpawnStatus::TooManyChildren;
        }
        if (options != nullptr && options->request.set_directory)
        {
            const uint64_t searched =
                Files::CheckDirectory(options->directory, {child_credentials.Get(), 0});
            if (searched != 0)
            {
                options->error = searched;
                return SpawnStatus::Refused;
            }
        }
    }
    if (!BuildProgramPath(program, buffers->working_directory, buffers->path))
    {
        return SpawnStatus::NameTooLong;
    }
    Files::ProgramFile file;
    const Files::Caller program_caller = {child_credentials.Get(), 0};
    switch (file.Open(buffers->path, program_caller))
    {
    case 0:
        break;
    case User::SyscallErrorNotFound:
    case User::SyscallErrorNotDirectory:
        return SpawnStatus::NotFound;
    case User::SyscallErrorIsDirectory:
        return SpawnStatus::IsDirectory;
    case User::SyscallErrorNameTooLong:
        return SpawnStatus::NameTooLong;
    case User::SyscallErrorLoop:
        return SpawnStatus::Loop;
    case User::SyscallErrorNotExecutable:
        return SpawnStatus::InvalidExecutable;
    case User::SyscallErrorBusy:
        return SpawnStatus::Busy;
    case User::SyscallErrorAccessDenied:
        return SpawnStatus::AccessDenied;
    default:
        return SpawnStatus::NoResources;
    }
    const ELF::Source source = {&file, ReadProgramFile};
    ELF::Image image;
    if (!ELF::Parse(source, file.Size(), UserMachine, &image) ||
        ImageOverlapsReserved(image, layout))
    {
        return SpawnStatus::InvalidExecutable;
    }

    // The credentials the open and the directory search were judged by stay `child_credentials`
    // (K6); `opened_as` keeps them for the retry below.
    Security::Snapshot opened_as(Security::Acquire(child_credentials.Get()));
    Security::Snapshot linked_credentials;
    bool reset = false;
    if (ApplyBits(child_credentials, file.Program(), options, &linked_credentials, &reset) !=
        SpawnStatus::Started)
    {
        return SpawnStatus::NoResources;
    }

    // Checked outside the process lock, since it reads the disk.
    const bool home_exists =
        parent == 0 && Files::CheckDirectory(HomeDirectory, Files::KernelCaller) == 0;
    auto* process = static_cast<ProcessRecord*>(Memory::AllocateZeroed(1, sizeof(ProcessRecord)));
    if (process == nullptr)
    {
        return SpawnStatus::NoResources;
    }
    ProcessId id = 0;
    uint32_t set_id_flags = 0;
    const ProcessRecord* inherited_from = nullptr;
    for (;;)
    {
        bool changed = false;
        {
            Sync::SpinLockGuard guard(process_lock);
            if (shutting_down)
            {
                Memory::Deallocate(process);
                return SpawnStatus::ShuttingDown;
            }
            ProcessRecord* parent_record = nullptr;
            for (ProcessRecord* candidate = process_list; candidate != nullptr;
                 candidate = candidate->next)
            {
                if (candidate->id == parent)
                {
                    parent_record = candidate;
                }
            }
            // Another thread of the parent may have changed its credentials since the child's were
            // derived, and a change that came before the link must reach the child (I1): nothing is
            // linked from an object the parent no longer holds. The snapshot's reference keeps its
            // address from being reused, so the comparison cannot be fooled.
            changed =
                parent_record != nullptr && !parent_record->credentials.Holds(parent_credentials);
            if (!changed)
            {
                const char* working_directory = home_exists ? HomeDirectory : "/";
                const ProcessId requested_group =
                    (flags & User::SpawnSetGroup) != 0 ? flags >> User::SpawnGroupShift : 0;
                // A confined child takes its parent's view origin, so a parent that is gone
                // cannot give it a fresh one.
                const bool confined_parent =
                    parent_credentials && parent_credentials->view != nullptr;
                if (confined_parent && parent_record == nullptr)
                {
                    Memory::Deallocate(process);
                    return SpawnStatus::NoResources;
                }
                if (requested_group != 0 && (parent_record == nullptr ||
                                             !GroupJoinableLocked(*parent_record, requested_group)))
                {
                    Memory::Deallocate(process);
                    return SpawnStatus::InvalidArguments;
                }
                // Last test that can refuse: after it the record is linked, and RemoveProcess
                // gives these back on every way out.
                const Accounts::Payer payer =
                    PayerFor(*linked_credentials, parent_credentials.Get(), options != nullptr);
                if (parent_record != nullptr)
                {
                    if (parent_record->live_children >=
                        Security::EffectiveChildLimit(parent_record->child_limit,
                                                      *parent_credentials))
                    {
                        Memory::Deallocate(process);
                        return SpawnStatus::TooManyChildren;
                    }
                }
                if (!Accounts::Charge(payer, Accounts::Resource::Processes, 1))
                {
                    Memory::Deallocate(process);
                    return SpawnStatus::TooManyChildren;
                }
                if (!Accounts::Charge(payer, Accounts::Resource::KernelBytes,
                                      sizeof(ProcessRecord)))
                {
                    Accounts::Uncharge(payer, Accounts::Resource::Processes, 1);
                    Memory::Deallocate(process);
                    return SpawnStatus::NoResources;
                }
                process->program.payer = payer;
                if (parent_record != nullptr)
                {
                    ++parent_record->live_children;
                    working_directory = parent_record->working_directory;
                }
                for (size_t index = 0; index < sizeof(process->working_directory); ++index)
                {
                    process->working_directory[index] = working_directory[index];
                    if (working_directory[index] == '\0')
                    {
                        break;
                    }
                }
                process->child_limit = static_cast<uint32_t>(User::DefaultChildLimit);
                id = next_process_id++;
                process->id = id;
                process->next_thread_id = 2;
                process->parent = parent;
                process->start_tick = Time::TickCount();
                // The kernel starts init in a session of its own, without a controlling terminal.
                if ((flags & User::SpawnSessionLeader) != 0 || parent_record == nullptr)
                {
                    process->session = id;
                    process->group = id;
                }
                else
                {
                    process->session = parent_record->session;
                    process->terminal = parent_record->terminal;
                    process->group = requested_group != 0                 ? requested_group
                                     : (flags & User::SpawnSetGroup) != 0 ? id
                                                                          : parent_record->group;
                }
                process->file_mask =
                    parent_record != nullptr ? parent_record->file_mask : DefaultFileMask;
                if (options != nullptr && options->request.set_file_mask)
                {
                    process->file_mask = options->request.file_mask;
                }
                if (reset)
                {
                    process->file_mask = DefaultFileMask;
                }
                process->view_origin = linked_credentials->view == nullptr ? 0
                                       : confined_parent ? parent_record->view_origin
                                                         : id;
                set_id_flags = linked_credentials->flags;
                LinkLocked(process, linked_credentials);
                inherited_from = parent_record;
            }
        }
        if (!changed)
        {
            break;
        }
        // Outside every lock: the objects it replaces may be freed here (I19).
        {
            Security::Snapshot current;
            {
                Sync::SpinLockGuard guard(process_lock);
                const ProcessRecord* parent_record = FindProcessLocked(parent);
                if (parent_record != nullptr)
                {
                    current = parent_record->credentials.Take();
                }
            }
            parent_credentials = std::move(current);
        }
        child_credentials = Security::Snapshot();
        linked_credentials = Security::Snapshot();
        const SpawnStatus derived =
            DeriveChild(parent_credentials, parent, options, &child_credentials);
        if (derived != SpawnStatus::Started)
        {
            Memory::Deallocate(process);
            return derived;
        }
        // The execute and search checks were made as other ids: nothing starts from them.
        if (!Security::SameIds(*opened_as, *child_credentials))
        {
            Memory::Deallocate(process);
            return SpawnStatus::TooManyChildren;
        }
        if (ApplyBits(child_credentials, file.Program(), options, &linked_credentials, &reset) !=
            SpawnStatus::Started)
        {
            Memory::Deallocate(process);
            return SpawnStatus::NoResources;
        }
    }
    // The environment of the caller is kept until the loop ends, so a retry cannot leave a stale
    // one in either direction (K3).
    if (reset && !CopyEnvironment(SetIdEnvironment, sizeof(SetIdEnvironment), &arguments))
    {
        RemoveProcess(process);
        return SpawnStatus::NoResources;
    }
    // The child is linked with its parent's directory, which an unmount already counts, and takes
    // the asked one under the same lock chdir uses.
    if (options != nullptr && options->request.set_directory)
    {
        const uint64_t changed = Files::ChangeDirectory(
            options->directory, process->working_directory, {child_credentials.Get(), 0});
        if (changed != 0)
        {
            options->error = changed;
            RemoveProcess(process);
            return SpawnStatus::Refused;
        }
    }
    if ((flags & User::SpawnTraced) != 0)
    {
        // The child's uids and rights as linked, after a set-uid program's bits: a program that
        // would run with more than its parent is never traced.
        uint64_t allowed = User::SyscallErrorNotPermitted;
        {
            Sync::SpinLockGuard guard(process_lock);
            const Security::Credentials* theirs = process->credentials.Peek();
            if (parent_credentials && theirs != nullptr)
            {
                allowed = Security::MayTrace(
                    {parent, parent_credentials->user, parent_credentials->rights},
                    {process->id, parent, false, theirs->real_user, theirs->user,
                     theirs->saved_user, theirs->rights});
            }
            if (allowed == 0)
            {
                process->tracer = parent;
                process->trace_start = true;
            }
        }
        if (allowed != 0)
        {
            if (options != nullptr)
            {
                options->error = allowed;
            }
            RemoveProcess(process);
            return SpawnStatus::Refused;
        }
    }
    // The parent is the caller, which cannot change its descriptors while it waits here.
    const uint32_t descriptor_bound = options != nullptr && options->request.limit_descriptors
                                          ? options->request.descriptors
                                          : Files::InheritAll;
    bool descriptors_ready = false;
    if (inherited_from == nullptr)
    {
        descriptors_ready = Files::OpenConsole(&process->files, ConsoleTerminal());
    }
    else if (reset)
    {
        descriptors_ready =
            Files::InheritSetId(&process->files, &inherited_from->files, descriptor_bound) == 0;
    }
    else
    {
        descriptors_ready =
            Files::Inherit(&process->files, &inherited_from->files, descriptor_bound);
    }
    if (!descriptors_ready)
    {
        Files::CloseAll(&process->files);
        RemoveProcess(process);
        return SpawnStatus::NoResources;
    }
    if (inherited_from != nullptr && IsSessionLeader(*process))
    {
        AcquireTerminal(process, User::StandardInput);
    }

    SetProcessName(process, program);
    arguments.process_id = id;
    arguments.flags = ProgramFlags(set_id_flags);
    InitializeUserProgram(&process->program);
    if (options != nullptr && options->request.page_limit != 0)
    {
        process->program.page_limit = options->request.page_limit;
    }
    process->program.layout = layout;
    process->program.execution_context.syscall_handlers = &ProcessSyscallHandlers;
    process->program.execution_context.syscall_context = process;
    if (inherited_from != nullptr)
    {
        if (reset)
        {
            Signals::Reset(&process->program.execution_context.signals);
        }
        else
        {
            Signals::Inherit(&process->program.execution_context.signals,
                             inherited_from->program.execution_context.signals);
        }
    }
    if (void* storage = Memory::AllocateZeroed(1, sizeof(LazyImage)))
    {
        process->program.lazy = new (storage) LazyImage();
    }
    const bool loaded = LoadUserProgram(image, source, arguments, &process->program);
    if (LazyImage* lazy = process->program.lazy)
    {
        if (lazy->count == 0)
        {
            process->program.lazy = nullptr;
            lazy->~LazyImage();
            Memory::Deallocate(lazy);
        }
        else
        {
            file.MoveTo(&lazy->file);
        }
    }
    // Spawned programs are time-sliced: user mode runs with interrupts unmasked, and each timer
    // tick may switch to another ready task.
    process->program.execution_context.preemption_enabled = true;
    if (!loaded || !Scheduler::CreateTask(RunProcess, process, &process->task))
    {
        ReleaseSession(*process);
        Files::CloseAll(&process->files);
        ReleaseUserProgram(&process->program);
        RemoveProcess(process);
        return SpawnStatus::NoResources;
    }
    // A child takes the terminal only from a parent that has it, so a background job cannot take
    // it from the shell by starting a program of its own.
    if ((flags & User::SpawnBackground) == 0 && !IsSessionLeader(*process))
    {
        Sync::SpinLockGuard guard(process_lock);
        const ProcessRecord* parent_record = FindProcessLocked(parent);
        if (process->terminal != nullptr && parent_record != nullptr &&
            parent_record->group == process->terminal->ForegroundGroup())
        {
            process->terminal->SetForegroundGroup(process->group);
        }
    }
    Console::NotifyStatusChanged();
    *process_id = id;
    return SpawnStatus::Started;
}

bool Wait(ProcessId process_id, uint64_t* exit_status)
{
    ProcessPin pin;
    ProcessRecord* process = pin.Acquire(process_id);
    if (process == nullptr || !Scheduler::Wait(process->task, nullptr) ||
        !Scheduler::ReapTask(process->task))
    {
        return false;
    }
    if (exit_status != nullptr)
    {
        // Until the record is unlinked, a kill from another process can still reach it.
        Sync::SpinLockGuard guard(process_lock);
        *exit_status = process->exit_status;
    }
    ReleaseUserProgram(&process->program);
    {
        // Once the foreground group's last process is reaped, the terminal returns to the
        // waiter, if it is in the same session.
        Sync::SpinLockGuard guard(process_lock);
        bool group_remains = false;
        for (const ProcessRecord* other = process_list; other != nullptr; other = other->next)
        {
            group_remains = group_remains || (other != process && other->group == process->group);
        }
        const ProcessRecord* waiter = FindProcessLocked(process->parent);
        Terminals::Terminal* terminal = process->terminal;
        if (terminal != nullptr && terminal->ForegroundGroup() == process->group && !group_remains)
        {
            terminal->SetForegroundGroup(
                waiter != nullptr && waiter->terminal == terminal ? waiter->group : 0);
        }
    }
    RemoveProcess(process);
    Console::NotifyStatusChanged();
    return true;
}

Signals::Decision TakeSignal(UserExecutionContext* context)
{
    auto* process = static_cast<ProcessRecord*>(context->syscall_context);
    if (process == nullptr || Signals::Deliverable(context->signals) == 0)
    {
        return Signals::TakeNext(&context->signals);
    }
    const uint64_t flags = process_lock.LockIrqSave();
    const Signals::Decision decision = Signals::TakeNext(&context->signals);
    if (decision.kind == Signals::DecisionKind::Stop && !process->exiting && !process->stopped &&
        (decision.signal == User::SignalStop ||
         !GroupOrphanedLocked(process->group, process->session)))
    {
        SetStoppedLocked(process, true);
        process->stop_signal = decision.signal;
        ReportToParentLocked(process, Report::Stopped);
    }
    process_lock.UnlockIrqRestore(flags);
    return decision;
}

bool TraceTrap(UserExecutionContext* context)
{
    auto* process = static_cast<ProcessRecord*>(context->syscall_context);
    Sync::SpinLockGuard guard(process_lock);
    if (process->tracer == 0)
    {
        return false;
    }
    context->trace_step = false;
    if (!process->stopped)
    {
        SetStoppedLocked(process, true);
        process->stop_signal = User::SignalTrap;
        process->stop_thread = context->thread_id;
        ReportToParentLocked(process, Report::Stopped);
    }
    return true;
}

bool HoldWhileStopped(UserExecutionContext* context, void* frame)
{
    if (!context->stopped)
    {
        return false;
    }
    auto* process = static_cast<ProcessRecord*>(context->syscall_context);
    const uint64_t flags = process_lock.LockIrqSave();
    context->trace_frame = frame;
    while (context->stopped &&
           (Signals::Deliverable(context->signals) & Signals::Bit(User::SignalKill)) == 0)
    {
        Scheduler::WaitOn(process->resumed, process_lock);
    }
    context->trace_frame = nullptr;
    process_lock.UnlockIrqRestore(flags);
    return true;
}

bool StopOtherProcesses(ProcessId caller)
{
    // A record with no task yet is a Spawn in progress: it will have one, so it counts as running
    // until it does and a later pass kills it.
    const auto others_running = [caller](bool begin)
    {
        Sync::SpinLockGuard guard(process_lock);
        if (begin)
        {
            shutting_down = true;
        }
        const ProcessRecord* caller_record = FindProcessLocked(caller);
        bool running = false;
        for (ProcessRecord* candidate = process_list; candidate != nullptr;
             candidate = candidate->next)
        {
            if (DescendsFromLocked(caller_record, candidate->id) ||
                (candidate->task != 0 &&
                 Scheduler::GetState(candidate->task) == Scheduler::TaskState::Complete))
            {
                continue;
            }
            RequestKillLocked(candidate);
            running = true;
        }
        return running;
    };
    others_running(true);
    const uint64_t deadline = Time::TickCount() + 2 * static_cast<uint64_t>(Time::TicksPerSecond());
    while (Time::TickCount() < deadline)
    {
        Scheduler::SleepUntil(Time::TickCount() + 1);
        if (!others_running(false))
        {
            return true;
        }
    }
    return !others_running(false);
}

// Session leaders (the shell) and init are never interrupted or stopped, so Ctrl+C at the shell's
// own prompt only discards the line.
bool InterruptGroup(uint64_t group, int signal)
{
    Sync::SpinLockGuard guard(process_lock);
    bool interrupted = false;
    for (ProcessRecord* candidate = process_list; candidate != nullptr; candidate = candidate->next)
    {
        if (candidate->group == group && !IsSessionLeader(*candidate))
        {
            SendSignalLocked(candidate, signal);
            interrupted = true;
        }
    }
    return interrupted;
}

// Another member if the leader has gone.
void ForegroundProgramName(uint64_t group, char* buffer, size_t capacity)
{
    if (buffer == nullptr || capacity == 0)
    {
        return;
    }
    Sync::SpinLockGuard guard(process_lock);
    const ProcessRecord* foreground = nullptr;
    for (const ProcessRecord* candidate = process_list; candidate != nullptr;
         candidate = candidate->next)
    {
        if (candidate->group == group && (foreground == nullptr || candidate->id == group))
        {
            foreground = candidate;
        }
    }
    const char* name = foreground != nullptr ? foreground->name : "kernel";
    size_t length = 0;
    for (; name[length] != '\0' && length < capacity - 1; ++length)
    {
        buffer[length] = name[length];
    }
    buffer[length] = '\0';
}

} // namespace FeatherOS::Process
