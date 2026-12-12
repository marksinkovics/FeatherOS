#ifndef FEATHEROS_MEMORY_MEMORY_OBJECT_H
#define FEATHEROS_MEMORY_MEMORY_OBJECT_H

#include "kernel/accounts.h"

#include <stdint.h>

// A memory object: a fixed set of zeroed frames that any number of processes can map. It is sized
// once (D4 in docs/design/M36.md), so frames never appear or vanish under a mapping. Calls return
// a value or a User::SyscallError* code.
//
// The reference count and the system total are atomic and every holder of a reference may read
// the size and the frames without a lock once the object is sized, so mapping code can do it under
// memory_lock. The one lock here, object_lock, guards only the transition to sized and is a leaf:
// the owner hooks, which take process_lock and then memory_lock, run with it not held, and nothing
// here is called with a spinlock held, since sizing and freeing allocate and zero frames.
namespace FeatherOS::Memory
{

// Declared in regions.h, which only points at one.
class Object;

// How an object's pages count against the process that sized it; SizeObject charges before it
// allocates a frame and gives back with uncharge on every failure. owner is that process's ID,
// which the kernel never reuses, so a hook that finds no such process has nothing to do and can
// never reach another one. They are called with no lock held that they take, may take
// process_lock and memory_lock, and must not call back into this module.
struct ObjectOwnerHooks
{
    // False when the owner is gone or the pages do not fit its limit or its user's account:
    // nothing was charged. Otherwise *payer is who the account was charged, which the object keeps.
    bool (*charge)(uint64_t owner, uint64_t pages, Accounts::Payer* payer);
    // Gives back what charge took, the account's share to `payer` whether the owner is still there
    // or not.
    void (*uncharge)(uint64_t owner, uint64_t pages, const Accounts::Payer& payer);
};
// Before any object is sized. Without hooks nothing is charged.
void SetObjectOwnerHooks(const ObjectOwnerHooks& hooks);

// One reference, size 0, or null if memory is short.
Object* CreateObject();

// Reserves `pages` of the system total (at most half the machine's frames, for all objects) and
// the owner's charge, then allocates and zeroes the frames with no lock held, then publishes them
// under object_lock if the object is still unsized. A failure, or losing a race to size the
// object, frees everything and gives both shares back once, leaving the object as it was.
// Sized already: 0 for the same page count, SyscallErrorInvalidArgument for another. 0 pages on an
// unsized object does nothing. SyscallErrorFileTooLarge above MaximumObjectPages,
// SyscallErrorNoMemory for the cap, the owner's limit or a missing frame.
uint64_t SizeObject(Object* object, uint64_t pages, uint64_t owner);

// A holder must already have a reference, so the count is never raised from 0.
void RetainObject(Object* object);
// The last release frees the frames and the array, gives back the system total, and calls the
// uncharge hook for the owner. No spinlock may be held: freeing 65536 frames takes a while.
void ReleaseObject(Object* object);

// 0 until the object is sized. Lock-free.
uint64_t ObjectPages(const Object* object);
// The frame of `page`, which must be below ObjectPages().
uint64_t ObjectFrame(const Object* object, uint64_t page);

// Pages of every sized object, for /proc/meminfo.
uint64_t SharedObjectPages();
// For the host tests: the system cap in pages; 0 restores half the machine's frames.
void SetObjectPageCap(uint64_t pages);

} // namespace FeatherOS::Memory

#endif
