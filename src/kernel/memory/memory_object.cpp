#include "kernel/memory/memory_object.h"

#include "kernel/memory/heap.h"
#include "kernel/memory/page_allocator.h"
#include "kernel/string/memory_functions.h"
#include "kernel/sync/spinlock.h"
#include "user/syscall_abi.h"

#include <atomic>
#include <new>

namespace FeatherOS::Memory
{

// pages, frames, owner, payer and charged are written once, under object_lock, before sized is
// stored with release ordering; a reader that sees sized with acquire ordering sees them all.
class Object
{
public:
    std::atomic<uint32_t> references{1};
    std::atomic<bool> sized{false};
    uint64_t pages = 0;
    uint64_t* frames = nullptr;
    uint64_t owner = 0;
    Accounts::Payer payer = {};
    bool charged = false;
};

namespace
{

constinit Sync::SpinLock object_lock;
ObjectOwnerHooks hooks = {};
std::atomic<uint64_t> shared_pages{0};
std::atomic<uint64_t> cap_override{0};

uint64_t SystemCap()
{
    const uint64_t override_pages = cap_override.load(std::memory_order_relaxed);
    if (override_pages != 0)
    {
        return override_pages;
    }
    PageAllocatorStats stats = {};
    GetPageAllocatorStats(&stats);
    return stats.total_frames / 2;
}

void FreeFrames(const uint64_t* frames, uint64_t count)
{
    for (uint64_t index = 0; index < count; ++index)
    {
        FreePageFrame(frames[index]);
    }
}

// Zeroed before any process can see them (I5).
uint64_t* AllocateFrames(uint64_t pages)
{
    auto* frames = static_cast<uint64_t*>(AllocateZeroed(pages, sizeof(uint64_t)));
    if (frames == nullptr)
    {
        return nullptr;
    }
    const uint64_t hhdm_offset = HhdmOffset();
    for (uint64_t allocated = 0; allocated < pages; ++allocated)
    {
        if (!AllocatePageFrame(&frames[allocated]))
        {
            FreeFrames(frames, allocated);
            Deallocate(frames);
            return nullptr;
        }
        memset(reinterpret_cast<void*>(static_cast<uintptr_t>(hhdm_offset + frames[allocated])), 0,
               PageSize);
    }
    return frames;
}

// Takes `pages` of the system total if they stay within the cap.
bool ReserveSystemPages(uint64_t pages)
{
    const uint64_t cap = SystemCap();
    uint64_t current = shared_pages.load(std::memory_order_relaxed);
    do
    {
        if (current > cap || pages > cap - current)
        {
            return false;
        }
    } while (
        !shared_pages.compare_exchange_weak(current, current + pages, std::memory_order_relaxed));
    return true;
}

void ReleaseSystemPages(uint64_t pages)
{
    shared_pages.fetch_sub(pages, std::memory_order_relaxed);
}

void GiveBackReservation(uint64_t owner, uint64_t pages, const Accounts::Payer& payer)
{
    if (hooks.charge != nullptr && hooks.uncharge != nullptr)
    {
        hooks.uncharge(owner, pages, payer);
    }
    ReleaseSystemPages(pages);
}

uint64_t SizedAs(const Object* object, uint64_t pages)
{
    return object->pages == pages ? 0 : User::SyscallErrorInvalidArgument;
}

} // namespace

void SetObjectOwnerHooks(const ObjectOwnerHooks& new_hooks)
{
    hooks = new_hooks;
}

Object* CreateObject()
{
    void* memory = Allocate(sizeof(Object));
    return memory == nullptr ? nullptr : new (memory) Object();
}

uint64_t SizeObject(Object* object, uint64_t pages, uint64_t owner)
{
    if (pages > User::MaximumObjectPages)
    {
        return User::SyscallErrorFileTooLarge;
    }
    if (object->sized.load(std::memory_order_acquire))
    {
        return SizedAs(object, pages);
    }
    if (pages == 0)
    {
        return 0;
    }
    // Both shares are taken before a frame is, so concurrent calls never hold more than the cap or
    // an owner's limit, and every exit below gives them back once. An owner that has gone by then
    // has nothing for the hooks to change.
    if (!ReserveSystemPages(pages))
    {
        return User::SyscallErrorNoMemory;
    }
    Accounts::Payer payer = {};
    if (hooks.charge != nullptr && !hooks.charge(owner, pages, &payer))
    {
        ReleaseSystemPages(pages);
        return User::SyscallErrorNoMemory;
    }
    uint64_t* const frames = AllocateFrames(pages);
    if (frames == nullptr)
    {
        GiveBackReservation(owner, pages, payer);
        return User::SyscallErrorNoMemory;
    }

    uint64_t result = 0;
    bool published = false;
    {
        Sync::SpinLockGuard guard(object_lock);
        if (object->sized.load(std::memory_order_relaxed))
        {
            result = SizedAs(object, pages);
        }
        else
        {
            object->pages = pages;
            object->frames = frames;
            object->owner = owner;
            object->payer = payer;
            object->charged = hooks.charge != nullptr;
            object->sized.store(true, std::memory_order_release);
            published = true;
        }
    }
    if (!published)
    {
        FreeFrames(frames, pages);
        Deallocate(frames);
        GiveBackReservation(owner, pages, payer);
    }
    return result;
}

void RetainObject(Object* object)
{
    object->references.fetch_add(1, std::memory_order_relaxed);
}

void ReleaseObject(Object* object)
{
    if (object->references.fetch_sub(1, std::memory_order_acq_rel) != 1)
    {
        return;
    }
    if (object->sized.load(std::memory_order_acquire))
    {
        FreeFrames(object->frames, object->pages);
        Deallocate(object->frames);
        ReleaseSystemPages(object->pages);
        if (object->charged && hooks.uncharge != nullptr)
        {
            hooks.uncharge(object->owner, object->pages, object->payer);
        }
    }
    object->~Object();
    Deallocate(object);
}

uint64_t ObjectPages(const Object* object)
{
    return object->sized.load(std::memory_order_acquire) ? object->pages : 0;
}

uint64_t ObjectFrame(const Object* object, uint64_t page)
{
    return object->frames[page];
}

uint64_t SharedObjectPages()
{
    return shared_pages.load(std::memory_order_relaxed);
}

void SetObjectPageCap(uint64_t pages)
{
    cap_override.store(pages, std::memory_order_relaxed);
}

} // namespace FeatherOS::Memory
