#ifndef FEATHEROS_MEMORY_USER_MAPPINGS_H
#define FEATHEROS_MEMORY_USER_MAPPINGS_H

#include "kernel/memory/virtual_memory.h"
#include "kernel/process.h"

#include <stdint.h>

// Anonymous and shared-object mappings in a process's mapping window. Both calls return a value or
// a User::SyscallError* code, take memory_lock for every change to the region list and the page
// tables, and shoot down and free frames only after dropping it.
namespace FeatherOS::Memory
{

// The pages are charged to mapped_page_count before any frame is allocated and given back on every
// failure, so concurrent calls never hold more than the page limit. The pages are zeroed before
// they are mapped. protection is Read or Read | Write; the pages are
// user pages, never executable. Fails with NoMemory, and then leaves no mapping, region or charge.
uint64_t MapAnonymous(Process::UserProgram& program, uint64_t pages, PageFlags protection);

// Takes [address, address + length) out of the window, rounding length up to whole pages; pages in
// it that are not mapped are skipped. The range is handled from its top in chunks of at most
// UnmapChunkPages, each changing the list and the page tables in one hold of memory_lock. Only a
// chunk that cuts a region in two while the list is full can fail (NoMemory, for lack of room to
// grow the list), and that is the first chunk unless another thread mapped into the range
// meanwhile; nothing of a failed chunk is changed.
constexpr uint64_t UnmapChunkPages = 4096;
// chunk_pages is a parameter for the host tests; the kernel uses UnmapChunkPages.
uint64_t Unmap(Process::UserProgram& program, uint64_t address, uint64_t length,
               uint64_t chunk_pages = UnmapChunkPages);

// Maps pages `first_page` onward of a sized object, which the caller holds a reference to, at an
// address of the kernel's choosing. protection is Read or Read | Write, as for MapAnonymous, so
// never executable. The region takes a reference of its own (I10), which Unmap, or ReleaseMappings
// at the process's end, gives back after the shootdown. SyscallErrorInvalidArgument for an
// unsized object or a range past its end; NoMemory when pages exceed the process's page limit,
// the window or the list is full, or memory is short, and then nothing is mapped, no reference is
// kept and the retain is undone. The object's pages are not charged to mapped_page_count (D5).
uint64_t MapObject(Process::UserProgram& program, Object* object, uint64_t first_page,
                   uint64_t pages, PageFlags protection);

// Removes every object region, as Unmap does, from the last thread's end (D7): after it the page
// tables hold no frame of an object, so DestroyAddressSpace frees only the process's own, and no
// reference of a zombie keeps an object alive. Anonymous regions stay for DestroyAddressSpace.
// Cannot fail and allocates nothing. Call it when no thread of the process can run.
// chunk_pages is a parameter for the host tests; the kernel uses UnmapChunkPages.
void ReleaseMappings(Process::UserProgram& program, uint64_t chunk_pages = UnmapChunkPages);
// For the teardown's check of I3.
bool HoldsObjectMappings(Process::UserProgram& program);

// The heap may grow up to, never into, the mapping window when it starts below it.
uint64_t HeapCeiling(uint64_t heap_start, uint64_t stack_region_base);
// A heap that would start inside the window starts above it.
uint64_t HeapStartOutsideWindow(uint64_t heap_start);

// The rule for every change to the window, shared with the object mappings. Clearing entries and
// shooting the other CPUs' TLBs down are two steps, with memory_lock dropped between them, and
// another thread may map one of the cleared addresses in between: its CPU could still hold the old
// translation and write to the old frame. So the hold that clears entries calls NoteUnmappedLocked,
// ReleaseUnmapped ends it (shootdown, free, count down), and a hold that installs a mapping while
// UnmappedPendingLocked is true makes the caller shoot down once more before the address is
// returned.
// A page's charge: the process's own page limit, then its payer's account. Both are given back
// together. Neither takes a lock of its own.
bool ChargePagesLocked(Process::UserProgram& program, uint64_t pages) REQUIRES(program.memory_lock);
void UnchargePagesLocked(Process::UserProgram& program, uint64_t pages)
    REQUIRES(program.memory_lock);
// Brings the account's charge for page tables (RegionList::TableFrames) in line with the region
// list. False, with nothing changed, only when it would have to grow and the account refuses.
bool SyncTableChargeLocked(Process::UserProgram& program) REQUIRES(program.memory_lock);

void NoteUnmappedLocked(Process::UserProgram& program) REQUIRES(program.memory_lock);
bool UnmappedPendingLocked(Process::UserProgram& program) REQUIRES(program.memory_lock);
// `noted` is whether NoteUnmappedLocked ran for these frames; the shootdown then comes first and
// the frames are freed after it. No lock held.
void ReleaseUnmapped(Process::UserProgram& program, const uint64_t* frames, uint64_t count,
                     bool noted);

// A joined thread's stack slot goes back, TLS area included: its pages are unmapped under
// memory_lock, the other CPUs are shot down, the frames are freed, and only then the slot's bit in
// stack_slots is cleared, so nothing can be placed in the slot while a CPU may still hold a
// translation of the old stack. The caller keeps the thread's record taken until this returns.
// A page a stray access to the slot maps in between stays mapped and is reused by the slot's next
// thread. No lock held.
void ReleaseThreadStack(Process::UserProgram& program, uint32_t slot);

} // namespace FeatherOS::Memory

#endif
