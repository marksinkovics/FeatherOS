#include "files.h"

#include "kernel/filesystem/devices.h"
#include "kernel/input/pointer.h"
#include "kernel/memory/heap.h"
#include "kernel/memory/page_allocator.h"
#include "kernel/sync/mutex.h"
#include "kernel/terminal/pseudo_terminal.h"
#include "kernel/terminal/terminal.h"

#include <atomic>

namespace FeatherOS::Files
{

constinit Sync::Mutex table_lock;

const Caller KernelCaller{&Security::Kernel, 0};

namespace
{

// The locks, in the order they are taken. Nothing takes an earlier one while holding a later one.
//
// namespace_lock serializes changes to the mount tree, and the working directories that an unmount
// checks. A task then holds at most one volume lock (Driver::VolumeLock; Quiesce is the exception).
// table_lock guards the descriptor tables, the open files' references and disk_files, and is held
// across no driver call and no wait for a volume lock. mount_lock is the VFS's. table_lock is also
// taken before process_lock: closing a pty master under it hangs up a session, which takes
// process_lock, and /proc's process status counts a table with both.
constinit Sync::Mutex namespace_lock;
// The role of a task that holds the volume lock of the file it works on, which guards the handle.
[[maybe_unused]] constinit Sync::Role held_volume;

#ifdef FEATHEROS_HOST_TEST
Testing::PauseHook pause_hook = nullptr;

void Pause(const char* point)
{
    if (pause_hook != nullptr)
    {
        pause_hook(point);
    }
}
#else
inline void Pause(const char* /*point*/) {}
#endif

} // namespace

struct OpenFile
{
    VFS::FileHandle handle GUARDED_BY(held_volume);
    Pipes::Pipe* pipe;
    // Descriptors naming this file, in every process, plus the holds and pins of tasks using it
    // without table_lock. The file closes when this reaches 0.
    uint32_t references GUARDED_BY(table_lock);
    // The slots naming this file, in every table; references minus the holds and pins. At 0 the
    // file is revoked: no new hold can start, and calls waiting on it fail.
    uint32_t descriptors GUARDED_BY(table_lock);
    Kind kind;
    bool readable;
    bool writable;
    bool append;
    bool nonblocking;
    Network::Sockets::Socket* socket;
    Terminals::Terminal* terminal;
    // A master's pair, or a slave's, which the descriptor holds open.
    PseudoTerminals::Pair* pair;
    // A PointerEvents file's cursor; Input::Pointer serializes its use.
    Input::Pointer::Reader pointer;
    // The number fstat reports for an object outside the mounts: never an address.
    uint64_t identity;
    // A Memory file's object, set before the file is published.
    Memory::Object* object;
    // A LocalSocket file's endpoint, set before the file is published.
    LocalSockets::Endpoint* local;
    // A console file's hang-up generation (Terminals::Exempt for any other); set before the file
    // is published and never changed.
    uint64_t generation;
};

namespace
{

constexpr uint64_t KnownFlags = User::OpenRead | User::OpenWrite | User::OpenCreate |
                                User::OpenTruncate | User::OpenAppend | User::OpenCloseOnExec |
                                User::OpenNonBlocking | User::OpenNoControllingTerminal |
                                User::OpenNoFollow | User::OpenExclusive;
constexpr uint32_t InitialOpenDiskFiles = 64;
constexpr uint32_t MaximumOpenDiskFiles = 1024;
constexpr uint32_t InitialDescriptors = 32;
// Linux's permissions for terminals, pipes and sockets.
constexpr uint32_t TerminalMode = 0620;
constexpr uint32_t PipeMode = 0600;
constexpr uint32_t PointerMode = 0666;
constexpr uint32_t SocketMode = 0777;
constexpr uint32_t FramebufferMode = 0660;
constexpr uint32_t MemoryObjectMode = 0600;
// The process console's open file is static and shared, so its number is fixed.
constexpr uint64_t ConsoleIdentity = 1;

// Disk, /tmp and /etc files open anywhere in the system, keyed by their filesystem and node. A VFS
// handle caches the file's size and where its data starts, so a second writer, or removing an
// open file, would act on stale state.
struct DiskFileUse
{
    VFS::FileKey key;
    uint32_t readers;
    bool writer;
};

// A heap array that doubles from InitialOpenDiskFiles to MaximumOpenDiskFiles; nothing holds a
// pointer into it across a call that adds an entry.
DiskFileUse* disk_files GUARDED_BY(table_lock) = nullptr;
uint32_t disk_file_capacity GUARDED_BY(table_lock) = 0;
uint32_t disk_file_count GUARDED_BY(table_lock) = 0;
FramebufferRelease framebuffer_release GUARDED_BY(table_lock) = nullptr;
// Files sent over local sockets and not yet received or dropped: each holds a reference and a
// descriptor count of its file.
uint32_t pinned_files GUARDED_BY(table_lock) = 0;
// Every process's console descriptors share this one, which is never freed.
OpenFile console = {{},   nullptr,         1,       1,       Kind::Terminal,   true,
                    true, false,           false,   nullptr, nullptr,          nullptr,
                    {},   ConsoleIdentity, nullptr, nullptr, Terminals::Exempt};

std::atomic<uint64_t> next_identity = ConsoleIdentity + 1;

// Terminals and pairs are static objects shared by several open files, so their numbers are kept
// by address; the table holds each at most once and cannot outgrow them.
struct KnownIdentity
{
    const void* object;
    uint64_t identity;
};
constexpr uint32_t MaximumKnownIdentities = 64;
KnownIdentity known_identities[MaximumKnownIdentities] GUARDED_BY(table_lock);
uint32_t known_identity_count GUARDED_BY(table_lock) = 0;

uint64_t StaticIdentityLocked(const void* object) REQUIRES(table_lock)
{
    for (uint32_t index = 0; index < known_identity_count; ++index)
    {
        if (known_identities[index].object == object)
        {
            return known_identities[index].identity;
        }
    }
    const uint64_t identity = next_identity.fetch_add(1);
    if (known_identity_count < MaximumKnownIdentities)
    {
        known_identities[known_identity_count++] = {object, identity};
    }
    return identity;
}

DiskFileUse* FindUse(const VFS::FileKey& key) REQUIRES(table_lock)
{
    for (uint32_t index = 0; index < disk_file_count; ++index)
    {
        if (disk_files[index].key == key)
        {
            return &disk_files[index];
        }
    }
    return nullptr;
}

uint64_t GrowDiskFilesLocked() REQUIRES(table_lock)
{
    const uint32_t capacity =
        disk_file_capacity == 0 ? InitialOpenDiskFiles : disk_file_capacity * 2;
    auto* grown = static_cast<DiskFileUse*>(Memory::AllocateZeroed(capacity, sizeof(DiskFileUse)));
    if (grown == nullptr)
    {
        return User::SyscallErrorNoMemory;
    }
    for (uint32_t index = 0; index < disk_file_count; ++index)
    {
        grown[index] = disk_files[index];
    }
    if (disk_files != nullptr)
    {
        Memory::Deallocate(disk_files);
    }
    disk_files = grown;
    disk_file_capacity = capacity;
    return 0;
}

// Room for one more distinct file, so an open can check before it creates anything.
uint64_t ReserveUseLocked() REQUIRES(table_lock)
{
    if (disk_file_count == MaximumOpenDiskFiles)
    {
        return User::SyscallErrorTooManyFilesInSystem;
    }
    return disk_file_count == disk_file_capacity ? GrowDiskFilesLocked() : 0;
}

uint64_t AddUse(const VFS::FileKey& key, bool writable) REQUIRES(table_lock)
{
    DiskFileUse* use = FindUse(key);
    if (use != nullptr)
    {
        if (writable || use->writer)
        {
            return User::SyscallErrorBusy;
        }
        ++use->readers;
        return 0;
    }
    const uint64_t reserved = ReserveUseLocked();
    if (reserved != 0)
    {
        return reserved;
    }
    disk_files[disk_file_count++] = {key, writable ? 0U : 1U, writable};
    return 0;
}

void DropUse(const VFS::FileKey& key, bool writable) REQUIRES(table_lock)
{
    DiskFileUse* use = FindUse(key);
    if (use == nullptr)
    {
        return;
    }
    if (writable)
    {
        use->writer = false;
    }
    else if (use->readers > 0)
    {
        --use->readers;
    }
    if (!use->writer && use->readers == 0)
    {
        *use = disk_files[--disk_file_count];
    }
}

Slot* FindSlot(Table* table, uint64_t descriptor) REQUIRES(table_lock)
{
    if (table == nullptr || descriptor >= table->capacity ||
        table->slots[descriptor].file == nullptr)
    {
        return nullptr;
    }
    return &table->slots[descriptor];
}

// A file descriptor, not the console.
OpenFile* FindFile(Table* table, uint64_t descriptor) REQUIRES(table_lock)
{
    Slot* slot = FindSlot(table, descriptor);
    return slot == nullptr || slot->file->kind != Kind::File ? nullptr : slot->file;
}

bool InUse(const VFS::FileKey& key)
{
    Sync::MutexGuard guard(table_lock);
    return FindUse(key) != nullptr;
}

bool HasWriter(const VFS::FileKey& key)
{
    Sync::MutexGuard guard(table_lock);
    const DiskFileUse* use = FindUse(key);
    return use != nullptr && use->writer;
}

// An open file's driver never changes, so it can be read to find the volume lock the handle needs.
Filesystem::Driver* DriverOf(const OpenFile* file) NO_THREAD_SAFETY_ANALYSIS
{
    return file->handle.driver;
}

// The object's own waits fail from here on, though nothing closes yet: the other end sees nothing
// until the last hold ends and DropReferenceLocked closes the file.
void RevokeLocked(OpenFile* file) REQUIRES(table_lock)
{
    switch (file->kind)
    {
    case Kind::Pipe:
        Pipes::Revoke(file->pipe, file->writable);
        break;
    case Kind::Socket:
        Network::Sockets::Revoke(file->socket);
        break;
    case Kind::LocalSocket:
        LocalSockets::Revoke(file->local);
        break;
    case Kind::PseudoTerminalMaster:
        PseudoTerminals::RevokeMaster(file->pair);
        break;
    case Kind::Terminal:
        if (file->pair != nullptr)
        {
            PseudoTerminals::RevokeSlave(file->pair);
        }
        break;
    default:
        break;
    }
}

// Drops one reference. Files other than disk files close here; the last reference to a disk file
// hands it back, for FinishClose to close outside table_lock under its volume lock.
OpenFile* DropReferenceLocked(OpenFile* file) REQUIRES(table_lock)
{
    if (file == &console || --file->references > 0)
    {
        return nullptr;
    }
    if (file->kind == Kind::Pipe)
    {
        Pipes::CloseEnd(file->pipe, file->writable);
        Memory::Deallocate(file);
        return nullptr;
    }
    if (file->kind == Kind::Framebuffer)
    {
        if (framebuffer_release != nullptr)
        {
            framebuffer_release(file);
        }
        Memory::Deallocate(file);
        return nullptr;
    }
    if (file->kind == Kind::PointerEvents)
    {
        Memory::Deallocate(file);
        return nullptr;
    }
    if (file->kind == Kind::Socket)
    {
        Network::Sockets::Close(file->socket);
        Memory::Deallocate(file);
        return nullptr;
    }
    if (file->kind == Kind::Terminal || file->kind == Kind::PseudoTerminalMaster)
    {
        if (file->kind == Kind::PseudoTerminalMaster)
        {
            PseudoTerminals::CloseMaster(file->pair);
        }
        else if (file->pair != nullptr)
        {
            PseudoTerminals::CloseSlave(file->pair);
        }
        Memory::Deallocate(file);
        return nullptr;
    }
    return file;
}

// Gives up what a descriptor or a pin holds of the file: its place among the descriptors and its
// reference. The console is shared by every table without being counted. A slave file counts its
// closed descriptors even with no hold left to revoke.
OpenFile* ReleaseDescriptorLocked(OpenFile* file) REQUIRES(table_lock)
{
    if (file != &console && --file->descriptors == 0 &&
        (file->references > 1 || (file->kind == Kind::Terminal && file->pair != nullptr)))
    {
        RevokeLocked(file);
    }
    return DropReferenceLocked(file);
}

OpenFile* DetachSlotLocked(Slot* slot) REQUIRES(table_lock)
{
    OpenFile* const file = slot->file;
    slot->file = nullptr;
    slot->close_on_exec = false;
    return ReleaseDescriptorLocked(file);
}

// Takes the file's volume lock, then table_lock to forget its use, as every closer does.
void FinishCloseHeld(OpenFile* file) REQUIRES(held_volume) EXCLUDES(table_lock)
{
    {
        Sync::MutexGuard guard(table_lock);
        if (VFS::IsTracked(file->handle))
        {
            DropUse(VFS::KeyOf(file->handle), file->writable);
        }
    }
    VFS::Close(&file->handle);
    Memory::Deallocate(file);
}

Sync::VolumeMutex* LockOf(Filesystem::Driver* driver)
{
    return driver != nullptr ? &driver->VolumeLock() : nullptr;
}

// Keeps a mount from being unmounted while its holder works on it; destroyed last.
class MountUser
{
protected:
    explicit MountUser(Filesystem::Driver* driver) : driver(driver) {}
    ~MountUser()
    {
        VFS::ReleaseMount(driver);
    }
    MountUser(const MountUser&) = delete;
    MountUser& operator=(const MountUser&) = delete;

    Filesystem::Driver* const driver;
};

// A mount the caller has already counted as in use, for VolumeHold to release.
struct CountedMount
{
    Filesystem::Driver* driver;
};

// Holds one volume lock, unless the task has it, for a sequence of calls that must not be
// interleaved with another task's on the same volume.
class SCOPED_CAPABILITY VolumeHold : private MountUser, private Sync::VolumeHoldBase
{
public:
    // A mount from VFS::AcquireMount, which may be null for none; the nested calls name paths on
    // it.
    explicit VolumeHold(CountedMount mount) ACQUIRE(held_volume) NO_THREAD_SAFETY_ANALYSIS
        : MountUser(mount.driver),
          Sync::VolumeHoldBase(LockOf(driver))
    {
    }
    // A driver whose open file the caller keeps, which holds its mount.
    explicit VolumeHold(Filesystem::Driver* target) ACQUIRE(held_volume) NO_THREAD_SAFETY_ANALYSIS
        : MountUser(nullptr),
          Sync::VolumeHoldBase(LockOf(target))
    {
    }
    ~VolumeHold() RELEASE() NO_THREAD_SAFETY_ANALYSIS = default;
};

void FinishClose(OpenFile* file) EXCLUDES(held_volume, table_lock)
{
    if (file != nullptr && file->kind == Kind::Memory)
    {
        // Freeing the frames of a big object takes a while, so it runs with no lock held.
        Memory::ReleaseObject(file->object);
        Memory::Deallocate(file);
        return;
    }
    if (file != nullptr && file->kind == Kind::LocalSocket)
    {
        // Close takes the local-socket lock, and releases queued files through Files, so it runs
        // with table_lock dropped.
        LocalSockets::Close(file->local);
        Memory::Deallocate(file);
        return;
    }
    if (file != nullptr)
    {
        const VolumeHold hold(DriverOf(file));
        FinishCloseHeld(file);
    }
}

void DropHold(OpenFile* file) EXCLUDES(held_volume, table_lock)
{
    OpenFile* last = nullptr;
    {
        Sync::MutexGuard guard(table_lock);
        last = DropReferenceLocked(file);
    }
    FinishClose(last);
}

} // namespace

struct HoldAccess
{
    static void Take(FileHold* hold, OpenFile* file) REQUIRES(table_lock)
    {
        ++file->references;
        hold->file = file;
    }
    static OpenFile* File(const FileHold& hold)
    {
        return hold.file;
    }
};

FileHold::~FileHold()
{
    Release();
}

void FileHold::Release()
{
    if (file != nullptr)
    {
        DropHold(file);
        file = nullptr;
    }
}

// Set before the file is published and never changed.
Network::Sockets::Socket* FileHold::Socket() const NO_THREAD_SAFETY_ANALYSIS
{
    return file != nullptr ? file->socket : nullptr;
}

namespace
{

bool Inheritable(const Slot& slot)
{
    return slot.file != nullptr && !slot.close_on_exec && slot.file->kind != Kind::Framebuffer;
}

// The array grows to the next power of two that holds needed slots, but not past the soft limit;
// callers check needed against it first. Slot pointers into the table do not survive this.
uint64_t GrowLocked(Table* table, uint64_t needed) REQUIRES(table_lock)
{
    if (needed <= table->capacity)
    {
        return 0;
    }
    uint32_t size = InitialDescriptors;
    while (size < needed)
    {
        size *= 2;
    }
    if (size > table->soft_limit)
    {
        size = table->soft_limit;
    }
    auto* grown = static_cast<Slot*>(Memory::AllocateZeroed(size, sizeof(Slot)));
    if (grown == nullptr)
    {
        return User::SyscallErrorNoMemory;
    }
    for (uint32_t index = 0; index < table->capacity; ++index)
    {
        grown[index] = table->slots[index];
    }
    if (table->slots != nullptr)
    {
        Memory::Deallocate(table->slots);
    }
    table->slots = grown;
    table->capacity = size;
    return 0;
}

// The lowest free descriptor at or above minimum and below the soft limit, growing the table when
// none is free; the result stays free until the caller fills it.
uint64_t FreeSlotLocked(Table* table, uint64_t minimum) REQUIRES(table_lock)
{
    if (minimum >= table->soft_limit)
    {
        return User::SyscallErrorTooManyOpenFiles;
    }
    const uint64_t end = table->capacity < table->soft_limit ? table->capacity : table->soft_limit;
    for (uint64_t descriptor = minimum; descriptor < end; ++descriptor)
    {
        if (table->slots[descriptor].file == nullptr)
        {
            return descriptor;
        }
    }
    if (table->capacity >= table->soft_limit)
    {
        return User::SyscallErrorTooManyOpenFiles;
    }
    const uint64_t descriptor = minimum > table->capacity ? minimum : table->capacity;
    const uint64_t grown = GrowLocked(table, descriptor + 1);
    return grown == 0 ? descriptor : grown;
}

// Anything at path, a link included.
bool Exists(const char* path)
{
    VFS::FileInfo info;
    return VFS::Stat(path, &info);
}

bool IsLink(const char* path)
{
    VFS::FileInfo info;
    return VFS::Stat(path, &info) && (info.mode & User::ModeTypeMask) == User::ModeSymbolicLink;
}

uint64_t WalkError(VFS::WalkResult result)
{
    switch (result)
    {
    case VFS::WalkResult::Done:
        return 0;
    case VFS::WalkResult::NotFound:
        return User::SyscallErrorNotFound;
    case VFS::WalkResult::NotDirectory:
        return User::SyscallErrorNotDirectory;
    case VFS::WalkResult::Loop:
        return User::SyscallErrorLoop;
    case VFS::WalkResult::Refused:
        return User::SyscallErrorAccessDenied;
    case VFS::WalkResult::NameTooLong:
        break;
    }
    return User::SyscallErrorNameTooLong;
}

// A path walked into its physical form, which the VFS calls take, and the hold of its volume
// until the object goes. The walk buffers are on the heap. It is the gate of its own walks.
class SCOPED_CAPABILITY Authorized final : public VFS::WalkGate
{
public:
    Authorized() EXCLUDES(held_volume) = default;
    ~Authorized() RELEASE() NO_THREAD_SAFETY_ANALYSIS
    {
        Release();
        if (second != nullptr)
        {
            Memory::Deallocate(second);
        }
    }
    Authorized(const Authorized&) = delete;
    Authorized& operator=(const Authorized&) = delete;
    Authorized(Authorized&&) = delete;
    Authorized& operator=(Authorized&&) = delete;

    // Walks path and holds the volume it is on.
    uint64_t Enter(const Caller& /*caller*/, const char* path, VFS::Follow follow, Want /*want*/)
        ACQUIRE() EXCLUDES(held_volume)
    {
        const uint64_t walked = Walk(path, follow, first ? &*first : nullptr);
        if (walked == 0)
        {
            Take(Path());
        }
        return walked;
    }

    // Walks both; holds the volume they share, or none if they are on two.
    uint64_t EnterPair(const Caller& /*caller*/, const char* from, Want /*from_want*/,
                       const char* to, Want /*to_want*/) ACQUIRE() EXCLUDES(held_volume)
    {
        second = static_cast<VFS::PathWalk*>(Memory::AllocateZeroed(1, sizeof(VFS::PathWalk)));
        uint64_t walked = Walk(from, VFS::Follow::NotLast, first ? &*first : nullptr);
        if (walked == 0)
        {
            walked = Walk(to, VFS::Follow::NotLast, second);
        }
        if (walked == 0)
        {
            same_volume = VFS::SameFilesystem(Path(), SecondPath());
            if (same_volume)
            {
                Take(Path());
            }
        }
        return walked;
    }

    // Walks path and holds nothing: for the calls that take no volume lock around their work.
    uint64_t Check(const Caller& /*caller*/, const char* path, VFS::Follow follow, Want /*want*/)
        EXCLUDES(held_volume)
    {
        return Walk(path, follow, first ? &*first : nullptr);
    }

    // Holds the volume of Path(), after Check.
    void Hold() ACQUIRE() EXCLUDES(held_volume)
    {
        Take(Path());
    }

    uint64_t Also(Want /*want*/) const
    {
        return 0;
    }

    const char* Path() const
    {
        return first->path;
    }
    const char* SecondPath() const
    {
        return second->path;
    }
    bool SameVolume() const
    {
        return same_volume;
    }

    VFS::WalkResult Leaving(const char* directory) override
    {
        if (VFS::IsDirectory(directory))
        {
            return VFS::WalkResult::Done;
        }
        VFS::FileInfo info;
        return VFS::Stat(directory, &info) ? VFS::WalkResult::NotDirectory
                                           : VFS::WalkResult::NotFound;
    }

    VFS::WalkResult ReadLink(const char* link, char* target, uint32_t capacity,
                             uint32_t* length) override
    {
        return VFS::ReadLink(link, target, capacity, length) ? VFS::WalkResult::Done
                                                             : VFS::WalkResult::NotFound;
    }

private:
    uint64_t Walk(const char* path, VFS::Follow follow, VFS::PathWalk* walk)
    {
        if (walk == nullptr)
        {
            return User::SyscallErrorNoMemory;
        }
        return WalkError(VFS::ResolvePath(path, follow, walk, *this));
    }

    void Take(const char* path) NO_THREAD_SAFETY_ANALYSIS
    {
        hold = new (hold_storage) VolumeHold(CountedMount{VFS::AcquireMount(path)});
    }

    void Release() NO_THREAD_SAFETY_ANALYSIS
    {
        if (hold != nullptr)
        {
            hold->~VolumeHold();
            hold = nullptr;
        }
    }

    Memory::HeapObject<VFS::PathWalk> first;
    VFS::PathWalk* second = nullptr;
    bool same_volume = false;
    VolumeHold* hold = nullptr;
    alignas(VolumeHold) unsigned char hold_storage[sizeof(VolumeHold)] = {};
};

struct PathText
{
    char text[User::MaximumPathLength];
};

// Paths reach Files already resolved to absolute form, so the parent is everything before the
// last '/'.
bool ParentExists(const char* path)
{
    const Memory::HeapObject<PathText> parent;
    if (!parent)
    {
        return false;
    }
    uint64_t last_separator = 0;
    uint64_t length = 0;
    for (; path[length] != '\0' && length < sizeof(parent->text) - 1; ++length)
    {
        parent->text[length] = path[length];
        if (path[length] == '/')
        {
            last_separator = length;
        }
    }
    parent->text[last_separator == 0 ? 1 : last_separator] = '\0';
    return VFS::IsDirectory(parent->text);
}

User::FileTime ToFileTime(const Filesystem::Timestamp& time)
{
    return {time.seconds, time.nanoseconds, 0};
}

// 0 is an ext2 special node whose kind the shared core does not tell.
User::FileType KindOfMode(uint32_t mode)
{
    switch (mode & User::ModeTypeMask)
    {
    case User::ModeRegular:
        return User::FileType::Regular;
    case User::ModeDirectory:
        return User::FileType::Directory;
    case User::ModeCharacterDevice:
    case User::ModeBlockDevice:
        return User::FileType::Device;
    case User::ModeFifo:
        return User::FileType::Pipe;
    case User::ModeSocket:
        return User::FileType::Socket;
    case User::ModeSymbolicLink:
        return User::FileType::SymbolicLink;
    default:
        return User::FileType::Unknown;
    }
}

User::FileStatus ToFileStatus(const VFS::FileInfo& info, bool read_only)
{
    return {
        .device = info.device,
        .node = info.node,
        .mode = info.mode,
        .link_count = info.link_count,
        .owner = info.owner,
        .group = info.group,
        .size = info.size,
        .access_time = ToFileTime(info.access_time),
        .modify_time = ToFileTime(info.modify_time),
        .change_time = ToFileTime(info.change_time),
        .type = KindOfMode(info.mode),
        .read_only = read_only,
    };
}

// Pipes, sockets and terminals live outside the mounts; a number counted at creation names them,
// since an address would show the kernel's layout.
User::FileStatus UnmountedStatus(uint64_t identity, uint32_t mode, User::FileType type,
                                 uint64_t size, bool read_only)
{
    User::FileStatus status = {};
    status.node = identity;
    status.mode = mode;
    status.link_count = 1;
    status.size = size;
    status.type = type;
    status.read_only = read_only;
    return status;
}

// A volume whose medium is gone answers EIO where it would say nothing was found.
uint64_t NotFoundError(const char* path)
{
    return VFS::IsDead(path) ? User::SyscallErrorInputOutput : User::SyscallErrorNotFound;
}

// Why an operation that changes path could not create it.
uint64_t CreateError(const char* path)
{
    if (VFS::IsDead(path))
    {
        return User::SyscallErrorInputOutput;
    }
    if (Exists(path))
    {
        return VFS::IsDirectory(path) ? User::SyscallErrorIsDirectory : User::SyscallErrorExists;
    }
    if (VFS::IsReadOnly(path))
    {
        return User::SyscallErrorReadOnly;
    }
    return ParentExists(path) ? VFS::LastError() : User::SyscallErrorNotFound;
}

enum class LastName : uint8_t
{
    Plain,
    Dot,
    DotDot,
};

// The last component of path as the caller wrote it, before resolving drops "." and "..".
LastName LastNameOf(const char* path)
{
    uint64_t end = 0;
    while (path[end] != '\0')
    {
        ++end;
    }
    while (end > 0 && path[end - 1] == '/')
    {
        --end;
    }
    uint64_t start = end;
    while (start > 0 && path[start - 1] != '/')
    {
        --start;
    }
    if (end - start == 1 && path[start] == '.')
    {
        return LastName::Dot;
    }
    return end - start == 2 && path[start] == '.' && path[start + 1] == '.' ? LastName::DotDot
                                                                            : LastName::Plain;
}

uint64_t MissingError(const char* path)
{
    return Exists(path) ? User::SyscallErrorNotDirectory : User::SyscallErrorNotFound;
}

uint64_t MountError(VFS::MountResult result)
{
    switch (result)
    {
    case VFS::MountResult::Done:
        return 0;
    case VFS::MountResult::NotFound:
        return User::SyscallErrorNotFound;
    case VFS::MountResult::Busy:
        return User::SyscallErrorBusy;
    case VFS::MountResult::UnknownType:
        return User::SyscallErrorUnknownFilesystemType;
    case VFS::MountResult::Full:
        return User::SyscallErrorNoMemory;
    case VFS::MountResult::Failed:
        return User::SyscallErrorInputOutput;
    case VFS::MountResult::ReadOnly:
        return User::SyscallErrorReadOnly;
    case VFS::MountResult::NoDevice:
        return User::SyscallErrorNoDevice;
    case VFS::MountResult::NotSupported:
        return User::SyscallErrorOperationNotSupported;
    case VFS::MountResult::Invalid:
        break;
    }
    return User::SyscallErrorInvalidArgument;
}

// The use key of the disk or /tmp file at path; false for anything else.
bool FileKeyOf(const char* path, VFS::FileKey* key)
{
    VFS::FileHandle handle;
    if (!VFS::Open(path, &handle))
    {
        return false;
    }
    const bool tracked = VFS::IsTracked(handle);
    *key = VFS::KeyOf(handle);
    VFS::Close(&handle);
    return tracked;
}

// A mode argument: 0 for fallback, else ModeGiven plus bits of at most 07777, of which 0777 count.
bool ModeBits(uint64_t mode, uint32_t fallback, uint32_t* bits)
{
    if (mode == 0)
    {
        *bits = fallback;
        return true;
    }
    if ((mode & User::ModeGiven) == 0 ||
        (mode & ~(User::ModeGiven | User::ModePermissionMask)) != 0)
    {
        return false;
    }
    *bits = static_cast<uint32_t>(mode) & 0777;
    return true;
}

Filesystem::Creation CreationFor(const Caller& caller, uint32_t bits)
{
    return {bits & ~caller.file_mask, caller.credentials->user, caller.credentials->group,
            caller.credentials->user == 0};
}

bool MayReserve(const Caller& caller)
{
    return caller.credentials->user == 0;
}

// What ChangeMode and ChangeOwner check alike once info is the target's: the caller owns it or is
// uid 0, the mount takes changes, and its filesystem stores owners.
uint64_t AttributeError(const char* path, const Caller& caller, const VFS::FileInfo& info)
{
    if (caller.credentials->user != 0 && caller.credentials->user != info.owner)
    {
        return User::SyscallErrorNotPermitted;
    }
    if (VFS::IsReadOnly(path))
    {
        return User::SyscallErrorReadOnly;
    }
    return VFS::StoresAttributes(path) ? 0 : User::SyscallErrorNotPermitted;
}

// By characters alone, which is enough for resolved paths.
bool IsWithin(const char* path, const char* base)
{
    uint64_t length = 0;
    while (base[length] != '\0' && path[length] == base[length])
    {
        ++length;
    }
    return base[length] == '\0' && (path[length] == '\0' || path[length] == '/');
}

// A file nothing else sees yet, with one reference; the caller sets the rest.
OpenFile* NewFile(Kind kind, bool readable, bool writable) NO_THREAD_SAFETY_ANALYSIS
{
    auto* file = static_cast<OpenFile*>(Memory::Allocate(sizeof(OpenFile)));
    if (file != nullptr)
    {
        *file = {
            .handle = {},
            .pipe = nullptr,
            .references = 1,
            .descriptors = 1,
            .kind = kind,
            .readable = readable,
            .writable = writable,
            .append = false,
            .nonblocking = false,
            .socket = nullptr,
            .terminal = nullptr,
            .pair = nullptr,
            .pointer = {},
            .identity = next_identity.fetch_add(1),
            .object = nullptr,
            .local = nullptr,
            .generation = Terminals::Exempt,
        };
    }
    return file;
}

// A slave's pair stays in use until the descriptor is closed, so terminal stays valid.
uint64_t AddTerminalLocked(Table* table, uint64_t flags, Kind kind, Terminals::Terminal* terminal,
                           PseudoTerminals::Pair* pair, uint64_t generation) REQUIRES(table_lock)
{
    const uint64_t descriptor = FreeSlotLocked(table, 0);
    if (User::IsSyscallError(descriptor))
    {
        return descriptor;
    }
    OpenFile* const file =
        NewFile(kind, (flags & User::OpenRead) != 0, (flags & User::OpenWrite) != 0);
    if (file == nullptr)
    {
        return User::SyscallErrorNoMemory;
    }
    file->nonblocking = (kind == Kind::PseudoTerminalMaster || kind == Kind::Framebuffer) &&
                        (flags & User::OpenNonBlocking) != 0;
    file->terminal = terminal;
    file->pair = pair;
    file->generation = generation;
    table->slots[descriptor] = {file, (flags & User::OpenCloseOnExec) != 0};
    return descriptor;
}

uint64_t AddPointerLocked(Table* table, uint64_t flags) REQUIRES(table_lock)
{
    const uint64_t descriptor = FreeSlotLocked(table, 0);
    if (User::IsSyscallError(descriptor))
    {
        return descriptor;
    }
    OpenFile* const file =
        NewFile(Kind::PointerEvents, (flags & User::OpenRead) != 0, (flags & User::OpenWrite) != 0);
    if (file == nullptr)
    {
        return User::SyscallErrorNoMemory;
    }
    file->nonblocking = (flags & User::OpenNonBlocking) != 0;
    file->pointer = Input::Pointer::Open();
    table->slots[descriptor] = {file, (flags & User::OpenCloseOnExec) != 0};
    return descriptor;
}

uint64_t OpenDeviceLocked(Table* table, uint64_t flags, uint32_t node,
                          const Controlling& controlling, const Security::Credentials& credentials)
    REQUIRES(table_lock)
{
    const Devices::Device device = Devices::DeviceOf(node);
    // Every refusal comes before anything is created, so a refused open changes nothing.
    if ((device == Devices::Device::Framebuffer || device == Devices::Device::Mouse) &&
        !Security::Has(credentials, User::RightSeat))
    {
        return User::SyscallErrorNotPermitted;
    }
    if ((device == Devices::Device::Console && credentials.user != 0) ||
        (device == Devices::Device::PseudoTerminalSlave && credentials.user != 0 &&
         credentials.user != Devices::SlaveOwner(Devices::PairOf(node))))
    {
        return User::SyscallErrorAccessDenied;
    }
    if (device == Devices::Device::Mouse)
    {
        return AddPointerLocked(table, flags);
    }
    PseudoTerminals::Pair* pair = nullptr;
    Terminals::Terminal* terminal = controlling.terminal;
    Kind kind = Kind::Terminal;
    switch (device)
    {
    case Devices::Device::ControllingTerminal:
        if (terminal == nullptr)
        {
            return User::SyscallErrorNoDevice;
        }
        pair = PseudoTerminals::AddSlave(terminal);
        break;
    case Devices::Device::PseudoTerminalMaster:
    {
        const uint64_t created = PseudoTerminals::Create(&pair);
        if (created != 0)
        {
            return created;
        }
        Devices::SetSlaveOwner(PseudoTerminals::Number(pair), credentials.user, credentials.group);
        terminal = nullptr;
        kind = Kind::PseudoTerminalMaster;
        break;
    }
    case Devices::Device::PseudoTerminalSlave:
    {
        const uint64_t opened = PseudoTerminals::OpenSlave(Devices::PairOf(node), &pair);
        if (opened != 0)
        {
            return opened;
        }
        terminal = PseudoTerminals::TerminalOf(pair);
        break;
    }
    case Devices::Device::Console:
        terminal = Devices::ConsoleOf(node);
        break;
    case Devices::Device::Framebuffer:
        terminal = nullptr;
        kind = Kind::Framebuffer;
        flags |= User::OpenCloseOnExec;
        break;
    default:
        return User::SyscallErrorNotFound;
    }
    // A console descriptor that is read, or opened by anyone but a real uid of 0, dies with the
    // console's next hang-up. Only a write-only one of init's or an administrator's outlives it, so
    // services that keep writing after a login ends still print.
    uint64_t generation = Terminals::Exempt;
    if (terminal != nullptr && Devices::IsConsole(terminal) &&
        ((flags & User::OpenRead) != 0 || credentials.real_user != 0))
    {
        generation = device == Devices::Device::ControllingTerminal &&
                             controlling.generation != Terminals::Exempt
                         ? controlling.generation
                         : terminal->Generation();
    }
    const uint64_t added = AddTerminalLocked(table, flags, kind, terminal, pair, generation);
    if (User::IsSyscallError(added) && pair != nullptr)
    {
        if (kind == Kind::PseudoTerminalMaster)
        {
            PseudoTerminals::CloseMaster(pair);
        }
        else
        {
            PseudoTerminals::RevokeSlave(pair);
            PseudoTerminals::CloseSlave(pair);
        }
    }
    return added;
}

uint64_t StatPath(const char* path, User::FileStatus* status, VFS::Follow follow,
                  const Caller& caller)
{
    if (path == nullptr || status == nullptr || caller.credentials == nullptr)
    {
        return User::SyscallErrorInvalidArgument;
    }
    Authorized authorized;
    const uint64_t walked = authorized.Enter(caller, path, follow, Want::Stat);
    if (walked != 0)
    {
        return walked;
    }
    VFS::FileInfo info;
    if (!VFS::Stat(authorized.Path(), &info))
    {
        return NotFoundError(authorized.Path());
    }
    *status = ToFileStatus(info, VFS::IsReadOnly(authorized.Path()));
    return 0;
}

// Why a new link cannot be made at path, in Linux's order, or 0.
uint64_t NewNameError(const char* path, Filesystem::LinkKind kind)
{
    if (Exists(path))
    {
        return User::SyscallErrorExists;
    }
    if (!ParentExists(path))
    {
        return User::SyscallErrorNotFound;
    }
    if (VFS::IsReadOnly(path))
    {
        return User::SyscallErrorReadOnly;
    }
    return VFS::SupportsLinks(path, kind) ? 0 : User::SyscallErrorNotPermitted;
}

bool IsSpecialDevice(const VFS::FileHandle& handle)
{
    uint32_t node;
    if (!VFS::DeviceNode(handle, &node))
    {
        return false;
    }
    const Devices::Device device = Devices::DeviceOf(node);
    return device == Devices::Device::ControllingTerminal ||
           device == Devices::Device::PseudoTerminalMaster ||
           device == Devices::Device::PseudoTerminalSlave || device == Devices::Device::Console ||
           device == Devices::Device::Framebuffer || device == Devices::Device::Mouse;
}

} // namespace

bool OpenConsole(Table* table, Terminals::Terminal* terminal)
{
    constexpr uint64_t Standard = User::StandardError - User::StandardInput + 1;
    OpenFile* closing[Standard] = {};
    {
        Sync::MutexGuard guard(table_lock);
        console.terminal = terminal;
        table->soft_limit = User::DefaultDescriptorLimit;
        table->hard_limit = User::MaximumDescriptorLimit;
        if (GrowLocked(table, User::StandardError + 1) != 0)
        {
            return false;
        }
        for (uint64_t descriptor = User::StandardInput; descriptor <= User::StandardError;
             ++descriptor)
        {
            if (table->slots[descriptor].file != nullptr)
            {
                closing[descriptor - User::StandardInput] =
                    DetachSlotLocked(&table->slots[descriptor]);
            }
            table->slots[descriptor] = {&console, false};
        }
    }
    for (OpenFile* file : closing)
    {
        FinishClose(file);
    }
    return true;
}

bool Inherit(Table* child, const Table* parent, uint32_t bound)
{
    Sync::MutexGuard guard(table_lock);
    child->soft_limit = parent->soft_limit;
    child->hard_limit = parent->hard_limit;
    const uint32_t end = parent->capacity < bound ? parent->capacity : bound;
    uint32_t span = 0;
    for (uint32_t descriptor = 0; descriptor < end; ++descriptor)
    {
        if (Inheritable(parent->slots[descriptor]))
        {
            span = descriptor + 1;
        }
    }
    if (span == 0)
    {
        return true;
    }
    uint32_t size = InitialDescriptors;
    while (size < span)
    {
        size *= 2;
    }
    auto* slots = static_cast<Slot*>(Memory::AllocateZeroed(size, sizeof(Slot)));
    if (slots == nullptr)
    {
        return false;
    }
    for (uint32_t descriptor = 0; descriptor < span; ++descriptor)
    {
        const Slot& slot = parent->slots[descriptor];
        if (Inheritable(slot))
        {
            ++slot.file->references;
            ++slot.file->descriptors;
            slots[descriptor] = {slot.file, false};
        }
    }
    child->slots = slots;
    child->capacity = size;
    return true;
}

uint64_t DescriptorLimits(Table* table, const User::ResourceLimits* requested,
                          User::ResourceLimits* previous)
{
    Sync::MutexGuard guard(table_lock);
    if (previous != nullptr)
    {
        *previous = {table->soft_limit, table->hard_limit};
    }
    if (requested == nullptr)
    {
        return 0;
    }
    if (requested->current > requested->maximum)
    {
        return User::SyscallErrorInvalidArgument;
    }
    if (requested->maximum > User::MaximumDescriptorLimit)
    {
        return User::SyscallErrorNotPermitted;
    }
    table->soft_limit = static_cast<uint32_t>(requested->current);
    table->hard_limit = static_cast<uint32_t>(requested->maximum);
    return 0;
}

Kind KindOf(const Table* table, uint64_t descriptor)
{
    Sync::MutexGuard guard(table_lock);
    if (table == nullptr || descriptor >= table->capacity ||
        table->slots[descriptor].file == nullptr)
    {
        return Kind::None;
    }
    return table->slots[descriptor].file->kind;
}

uint64_t Open(Table* table, const char* path, uint64_t flags, const Caller& caller,
              const Controlling& controlling, uint64_t mode)
{
    const bool writable = (flags & User::OpenWrite) != 0;
    const bool exclusive = (flags & User::OpenExclusive) != 0;
    uint32_t mode_bits = 0;
    if (table == nullptr || path == nullptr || caller.credentials == nullptr ||
        (flags & ~KnownFlags) != 0 || (flags & (User::OpenRead | User::OpenWrite)) == 0 ||
        ((flags & (User::OpenCreate | User::OpenTruncate | User::OpenAppend)) != 0 && !writable) ||
        (exclusive && (flags & User::OpenCreate) == 0) || !ModeBits(mode, 0666, &mode_bits))
    {
        return User::SyscallErrorInvalidArgument;
    }

    {
        Sync::MutexGuard guard(table_lock);
        const uint64_t free_descriptor = FreeSlotLocked(table, 0);
        if (User::IsSyscallError(free_descriptor))
        {
            return free_descriptor;
        }
    }
    const bool no_follow = (flags & User::OpenNoFollow) != 0;
    Authorized authorized;
    const uint64_t walked = authorized.Enter(
        caller, path, no_follow || exclusive ? VFS::Follow::NotLast : VFS::Follow::All,
        Want::Lookup);
    if (walked != 0)
    {
        return walked;
    }
    path = authorized.Path();
    if (exclusive && Exists(path))
    {
        return User::SyscallErrorExists;
    }
    if (no_follow && IsLink(path))
    {
        return User::SyscallErrorLoop;
    }

    VFS::FileHandle handle;
    if (!VFS::Open(path, &handle))
    {
        if (VFS::IsDirectory(path))
        {
            return User::SyscallErrorIsDirectory;
        }
        if ((flags & User::OpenCreate) == 0)
        {
            return NotFoundError(path);
        }
        uint64_t reserved = 0;
        {
            Sync::MutexGuard guard(table_lock);
            reserved = ReserveUseLocked();
        }
        if (reserved != 0)
        {
            return reserved;
        }
        if (!VFS::Create(path, &handle, CreationFor(caller, mode_bits)))
        {
            return CreateError(path);
        }
    }
    else if (writable && !VFS::IsWritable(handle))
    {
        VFS::Close(&handle);
        return User::SyscallErrorReadOnly;
    }
    handle.reserve = MayReserve(caller);
    Pause("open.created");
    uint32_t node;
    if (IsSpecialDevice(handle) && VFS::DeviceNode(handle, &node))
    {
        VFS::Close(&handle);
        Sync::MutexGuard guard(table_lock);
        return OpenDeviceLocked(table, flags, node, controlling, *caller.credentials);
    }
    OpenFile* const file = NewFile(Kind::File, (flags & User::OpenRead) != 0, writable);
    if (file == nullptr)
    {
        VFS::Close(&handle);
        return User::SyscallErrorNoMemory;
    }
    file->handle = handle;
    file->append = (flags & User::OpenAppend) != 0;
    file->nonblocking = (flags & User::OpenNonBlocking) != 0;
    // The file is counted as in use before it is published, so the bits can go in between: a
    // thread that finds the descriptor must find a file whose bits are already off.
    uint64_t counted = 0;
    {
        Sync::MutexGuard guard(table_lock);
        counted = FreeSlotLocked(table, 0);
        if (!User::IsSyscallError(counted) && VFS::IsTracked(handle))
        {
            const uint64_t added = AddUse(VFS::KeyOf(handle), writable);
            counted = User::IsSyscallError(added) ? added : counted;
        }
    }
    if (User::IsSyscallError(counted))
    {
        VFS::Close(&file->handle);
        Memory::Deallocate(file);
        return counted;
    }
    Pause("open.used");
    if (writable && VFS::IsTracked(file->handle) && !VFS::ClearSetIdBits(&file->handle))
    {
        const uint64_t error = VFS::LastError();
        FinishCloseHeld(file);
        return error;
    }
    uint64_t descriptor = 0;
    {
        Sync::MutexGuard guard(table_lock);
        descriptor = FreeSlotLocked(table, 0);
        if (!User::IsSyscallError(descriptor))
        {
            table->slots[descriptor] = {file, (flags & User::OpenCloseOnExec) != 0};
        }
    }
    if (User::IsSyscallError(descriptor))
    {
        FinishCloseHeld(file);
        return descriptor;
    }
    if ((flags & User::OpenTruncate) != 0 && !VFS::Truncate(&file->handle, 0))
    {
        const uint64_t error = VFS::LastError();
        OpenFile* closing = nullptr;
        {
            Sync::MutexGuard guard(table_lock);
            Slot& slot = table->slots[descriptor];
            closing = slot.file == file ? DetachSlotLocked(&slot) : nullptr;
        }
        if (closing != nullptr)
        {
            FinishCloseHeld(closing);
        }
        return error;
    }
    return descriptor;
}

// The pipe stays allocated while the hold lasts, though another thread closes the descriptor.
uint64_t HoldPipe(Table* table, uint64_t descriptor, bool write_end, FileHold* hold,
                  bool* nonblocking)
{
    Sync::MutexGuard guard(table_lock);
    Slot* slot = FindSlot(table, descriptor);
    if (slot == nullptr || slot->file->kind != Kind::Pipe || slot->file->writable != write_end)
    {
        return User::SyscallErrorBadDescriptor;
    }
    *nonblocking = slot->file->nonblocking;
    HoldAccess::Take(hold, slot->file);
    return 0;
}

uint64_t HoldMaster(Table* table, uint64_t descriptor, bool write, FileHold* hold,
                    bool* nonblocking)
{
    Sync::MutexGuard guard(table_lock);
    Slot* slot = FindSlot(table, descriptor);
    if (slot == nullptr || slot->file->kind != Kind::PseudoTerminalMaster ||
        !(write ? slot->file->writable : slot->file->readable))
    {
        return User::SyscallErrorBadDescriptor;
    }
    *nonblocking = slot->file->nonblocking;
    HoldAccess::Take(hold, slot->file);
    return 0;
}

// The file stays pinned while the reader waits for events.
uint64_t ReadPointer(Table* table, uint64_t descriptor, void* buffer, uint64_t length,
                     Pipes::InterruptCheck interrupted)
{
    OpenFile* file = nullptr;
    bool nonblocking = false;
    {
        Sync::MutexGuard guard(table_lock);
        Slot* slot = FindSlot(table, descriptor);
        if (slot == nullptr || slot->file->kind != Kind::PointerEvents || !slot->file->readable)
        {
            return User::SyscallErrorBadDescriptor;
        }
        file = slot->file;
        nonblocking = file->nonblocking;
        ++file->references;
    }
    const uint64_t result =
        Input::Pointer::Read(file->pointer, buffer, length, nonblocking, interrupted);
    DropHold(file);
    return result;
}

uint64_t Read(Table* table, uint64_t descriptor, void* buffer, uint64_t length,
              Pipes::InterruptCheck interrupted)
{
    const Kind kind = KindOf(table, descriptor);
    if (kind == Kind::Framebuffer || kind == Kind::Memory)
    {
        return User::SyscallErrorInvalidArgument;
    }
    if (kind == Kind::LocalSocket)
    {
        bool nonblocking = false;
        FileHold hold;
        LocalSockets::Endpoint* endpoint = nullptr;
        const uint64_t found = FindLocalSocket(table, descriptor, &hold, &endpoint, &nonblocking);
        uint32_t file_count = 0;
        return User::IsSyscallError(found)
                   ? found
                   : LocalSockets::Receive(endpoint, buffer, length, nullptr, &file_count,
                                           interrupted, nonblocking);
    }
    if (kind == Kind::PseudoTerminalMaster)
    {
        bool nonblocking = false;
        FileHold hold;
        if (HoldMaster(table, descriptor, false, &hold, &nonblocking) != 0)
        {
            return User::SyscallErrorBadDescriptor;
        }
        return PseudoTerminals::ReadMaster(HoldAccess::File(hold)->pair, buffer, length,
                                           interrupted, nonblocking);
    }
    if (kind == Kind::PointerEvents)
    {
        return ReadPointer(table, descriptor, buffer, length, interrupted);
    }
    if (kind == Kind::Pipe)
    {
        bool nonblocking = false;
        FileHold hold;
        if (HoldPipe(table, descriptor, false, &hold, &nonblocking) != 0)
        {
            return User::SyscallErrorBadDescriptor;
        }
        return Pipes::Read(HoldAccess::File(hold)->pipe, buffer, length, interrupted, nonblocking);
    }
    OpenFile* file = nullptr;
    {
        Sync::MutexGuard guard(table_lock);
        file = FindFile(table, descriptor);
        if (file == nullptr || !file->readable)
        {
            return User::SyscallErrorBadDescriptor;
        }
        ++file->references;
    }
    Pause("read.pinned");
    uint64_t result = User::SyscallErrorFailed;
    {
        const VolumeHold hold(DriverOf(file));
        uint64_t bytes_read;
        if (VFS::Read(&file->handle, buffer, length, &bytes_read))
        {
            result = bytes_read;
        }
    }
    DropHold(file);
    return result;
}

uint64_t Write(Table* table, uint64_t descriptor, const void* buffer, uint64_t length,
               Pipes::InterruptCheck interrupted)
{
    const Kind kind = KindOf(table, descriptor);
    if (kind == Kind::Framebuffer || kind == Kind::Memory)
    {
        return User::SyscallErrorInvalidArgument;
    }
    if (kind == Kind::LocalSocket)
    {
        bool nonblocking = false;
        FileHold hold;
        LocalSockets::Endpoint* endpoint = nullptr;
        const uint64_t found = FindLocalSocket(table, descriptor, &hold, &endpoint, &nonblocking);
        return User::IsSyscallError(found) ? found
                                           : LocalSockets::Send(endpoint, buffer, length, nullptr,
                                                                0, interrupted, nonblocking);
    }
    if (kind == Kind::PseudoTerminalMaster)
    {
        bool nonblocking = false;
        FileHold hold;
        if (HoldMaster(table, descriptor, true, &hold, &nonblocking) != 0)
        {
            return User::SyscallErrorBadDescriptor;
        }
        return PseudoTerminals::WriteMaster(HoldAccess::File(hold)->pair, buffer, length,
                                            interrupted, nonblocking);
    }
    if (kind == Kind::PointerEvents)
    {
        Sync::MutexGuard guard(table_lock);
        const Slot* slot = FindSlot(table, descriptor);
        return slot != nullptr && slot->file->kind == Kind::PointerEvents && slot->file->writable
                   ? length
                   : User::SyscallErrorBadDescriptor;
    }
    if (kind == Kind::Pipe)
    {
        bool nonblocking = false;
        FileHold hold;
        if (HoldPipe(table, descriptor, true, &hold, &nonblocking) != 0)
        {
            return User::SyscallErrorBadDescriptor;
        }
        return Pipes::Write(HoldAccess::File(hold)->pipe, buffer, length, interrupted, nonblocking);
    }
    OpenFile* file = nullptr;
    bool append = false;
    {
        Sync::MutexGuard guard(table_lock);
        file = FindFile(table, descriptor);
        if (file == nullptr || !file->writable)
        {
            return User::SyscallErrorBadDescriptor;
        }
        append = file->append;
        ++file->references;
    }
    uint64_t result = 0;
    {
        const VolumeHold hold(DriverOf(file));
        // Under the lock, so writes through other descriptors cannot land in between.
        if (append)
        {
            VFS::Seek(&file->handle, file->handle.size);
        }
        uint64_t bytes_written;
        const bool complete = VFS::Write(&file->handle, buffer, length, &bytes_written);
        // A short write (such as a full disk) still reports the bytes that did land.
        result = complete || bytes_written > 0 ? bytes_written : VFS::LastError();
    }
    DropHold(file);
    return result;
}

uint64_t CreatePipe(Table* table, uint64_t flags, uint64_t* read_end, uint64_t* write_end)
{
    if ((flags & ~(User::PipeCloseOnExec | User::PipeNonBlocking)) != 0)
    {
        return User::SyscallErrorInvalidArgument;
    }
    Sync::MutexGuard guard(table_lock);
    const uint64_t reader = FreeSlotLocked(table, 0);
    const uint64_t writer =
        User::IsSyscallError(reader) ? reader : FreeSlotLocked(table, reader + 1);
    if (User::IsSyscallError(writer))
    {
        return writer;
    }
    OpenFile* const reading = NewFile(Kind::Pipe, true, false);
    OpenFile* const writing = NewFile(Kind::Pipe, false, true);
    Pipes::Pipe* pipe = reading == nullptr || writing == nullptr ? nullptr : Pipes::Create();
    if (pipe == nullptr)
    {
        if (reading != nullptr)
        {
            Memory::Deallocate(reading);
        }
        if (writing != nullptr)
        {
            Memory::Deallocate(writing);
        }
        return User::SyscallErrorNoMemory;
    }
    const bool nonblocking = (flags & User::PipeNonBlocking) != 0;
    reading->pipe = pipe;
    reading->nonblocking = nonblocking;
    writing->pipe = pipe;
    writing->nonblocking = nonblocking;
    writing->identity = reading->identity;
    const bool close_on_exec = (flags & User::PipeCloseOnExec) != 0;
    table->slots[reader] = {reading, close_on_exec};
    table->slots[writer] = {writing, close_on_exec};
    *read_end = reader;
    *write_end = writer;
    return 0;
}

uint64_t CreateSocket(Table* table, uint64_t family, uint64_t type, uint64_t protocol)
{
    Network::Sockets::Socket* socket = nullptr;
    const uint64_t result = Network::Sockets::Create(family, type, protocol, &socket);
    if (User::IsSyscallError(result))
    {
        return result;
    }
    return AddSocket(table, socket, type & (User::SocketCloseOnExec | User::SocketNonBlocking));
}

uint64_t AddSocket(Table* table, Network::Sockets::Socket* socket, uint64_t flags)
{
    Sync::MutexGuard guard(table_lock);
    const uint64_t descriptor = FreeSlotLocked(table, 0);
    OpenFile* const file =
        User::IsSyscallError(descriptor) ? nullptr : NewFile(Kind::Socket, true, true);
    if (file == nullptr)
    {
        Network::Sockets::Close(socket);
        return User::IsSyscallError(descriptor) ? descriptor : User::SyscallErrorNoMemory;
    }
    file->nonblocking = (flags & User::SocketNonBlocking) != 0;
    file->socket = socket;
    table->slots[descriptor] = {file, (flags & User::SocketCloseOnExec) != 0};
    return descriptor;
}

namespace
{

void ReleaseQueuedFile(void* file)
{
    Unpin(static_cast<OpenFile*>(file));
}

// Before the first endpoint exists, so no queue can hold a file without a way to release it.
void RegisterFileRelease()
{
    LocalSockets::SetFileRelease(ReleaseQueuedFile);
}

} // namespace

uint64_t CreateLocalSocket(Table* table, uint64_t flags)
{
    RegisterFileRelease();
    LocalSockets::Endpoint* const endpoint = LocalSockets::Create();
    if (endpoint == nullptr)
    {
        return User::SyscallErrorNoMemory;
    }
    return AddLocalSocket(table, endpoint, flags);
}

uint64_t AddLocalSocket(Table* table, LocalSockets::Endpoint* endpoint, uint64_t flags)
{
    uint64_t descriptor;
    {
        Sync::MutexGuard guard(table_lock);
        descriptor = FreeSlotLocked(table, 0);
        OpenFile* const file =
            User::IsSyscallError(descriptor) ? nullptr : NewFile(Kind::LocalSocket, true, true);
        if (file != nullptr)
        {
            file->nonblocking = (flags & User::SocketNonBlocking) != 0;
            file->local = endpoint;
            table->slots[descriptor] = {file, (flags & User::SocketCloseOnExec) != 0};
            return descriptor;
        }
        if (!User::IsSyscallError(descriptor))
        {
            descriptor = User::SyscallErrorNoMemory;
        }
    }
    LocalSockets::Close(endpoint);
    return descriptor;
}

uint64_t CreateLocalSocketPair(Table* table, uint64_t flags, uint64_t owner, uint64_t* first,
                               uint64_t* second)
{
    RegisterFileRelease();
    LocalSockets::Endpoint* endpoints[2];
    const uint64_t created = LocalSockets::CreatePair(owner, &endpoints[0], &endpoints[1]);
    if (User::IsSyscallError(created))
    {
        return created;
    }
    uint64_t result = 0;
    {
        Sync::MutexGuard guard(table_lock);
        const uint64_t one = FreeSlotLocked(table, 0);
        const uint64_t two = User::IsSyscallError(one) ? one : FreeSlotLocked(table, one + 1);
        OpenFile* files[2] = {nullptr, nullptr};
        if (User::IsSyscallError(two))
        {
            result = two;
        }
        else
        {
            files[0] = NewFile(Kind::LocalSocket, true, true);
            files[1] = NewFile(Kind::LocalSocket, true, true);
            if (files[0] == nullptr || files[1] == nullptr)
            {
                result = User::SyscallErrorNoMemory;
                for (OpenFile* file : files)
                {
                    if (file != nullptr)
                    {
                        Memory::Deallocate(file);
                    }
                }
            }
        }
        if (result == 0)
        {
            const bool nonblocking = (flags & User::SocketNonBlocking) != 0;
            const bool close_on_exec = (flags & User::SocketCloseOnExec) != 0;
            for (uint32_t index = 0; index < 2; ++index)
            {
                files[index]->nonblocking = nonblocking;
                files[index]->local = endpoints[index];
            }
            table->slots[one] = {files[0], close_on_exec};
            table->slots[two] = {files[1], close_on_exec};
            *first = one;
            *second = two;
        }
    }
    if (result != 0)
    {
        LocalSockets::Close(endpoints[0]);
        LocalSockets::Close(endpoints[1]);
    }
    return result;
}

uint64_t CreateMemoryObject(Table* table, uint64_t flags)
{
    if ((flags & ~static_cast<uint64_t>(User::MemoryObjectCloseOnExec)) != 0)
    {
        return User::SyscallErrorInvalidArgument;
    }
    Memory::Object* const object = Memory::CreateObject();
    if (object == nullptr)
    {
        return User::SyscallErrorNoMemory;
    }
    Sync::MutexGuard guard(table_lock);
    const uint64_t descriptor = FreeSlotLocked(table, 0);
    OpenFile* const file =
        User::IsSyscallError(descriptor) ? nullptr : NewFile(Kind::Memory, true, true);
    if (file == nullptr)
    {
        Memory::ReleaseObject(object);
        return User::IsSyscallError(descriptor) ? descriptor : User::SyscallErrorNoMemory;
    }
    file->object = object;
    table->slots[descriptor] = {file, (flags & User::MemoryObjectCloseOnExec) != 0};
    return descriptor;
}

uint64_t FindMemoryObject(Table* table, uint64_t descriptor, Memory::Object** object)
{
    Sync::MutexGuard guard(table_lock);
    const Slot* slot = FindSlot(table, descriptor);
    if (slot == nullptr)
    {
        return User::SyscallErrorBadDescriptor;
    }
    if (slot->file->kind != Kind::Memory)
    {
        return User::SyscallErrorNoDevice;
    }
    // The slot's file holds a reference, so the count is above 0 and the retain cannot revive it.
    Memory::RetainObject(slot->file->object);
    *object = slot->file->object;
    return 0;
}

uint64_t Truncate(Table* table, uint64_t descriptor, uint64_t length, uint64_t owner)
{
    Memory::Object* object = nullptr;
    const uint64_t found = FindMemoryObject(table, descriptor, &object);
    if (found != 0)
    {
        return found == User::SyscallErrorNoDevice ? User::SyscallErrorInvalidArgument : found;
    }
    uint64_t result = User::SyscallErrorInvalidArgument;
    if (length <= static_cast<uint64_t>(INT64_MAX))
    {
        const uint64_t pages = length / Memory::PageSize + (length % Memory::PageSize != 0 ? 1 : 0);
        result = Memory::SizeObject(object, pages, owner);
    }
    Memory::ReleaseObject(object);
    return result;
}

int16_t PollEvents(Table* table, uint64_t descriptor)
{
    Sync::MutexGuard guard(table_lock);
    const Slot* slot = FindSlot(table, descriptor);
    if (slot == nullptr)
    {
        return User::PollInvalid;
    }
    const OpenFile* file = slot->file;
    switch (file->kind)
    {
    case Kind::Pipe:
        return Pipes::PollEvents(file->pipe, file->writable);
    case Kind::Socket:
        return Network::Sockets::PollEvents(file->socket);
    case Kind::LocalSocket:
        return LocalSockets::PollEvents(file->local);
    case Kind::PseudoTerminalMaster:
        return PseudoTerminals::PollMaster(file->pair);
    case Kind::Framebuffer:
        return 0;
    case Kind::PointerEvents:
        return static_cast<int16_t>(Input::Pointer::PollEvents(file->pointer) |
                                    (file->writable ? User::PollWritable : 0));
    default:
        // Files never make a reader or writer wait.
        return static_cast<int16_t>((file->readable ? User::PollReadable : 0) |
                                    (file->writable ? User::PollWritable : 0));
    }
}

void SetFramebufferRelease(FramebufferRelease release)
{
    Sync::MutexGuard guard(table_lock);
    framebuffer_release = release;
}

uint64_t HoldFramebuffer(Table* table, uint64_t descriptor, const void** owner, bool* nonblocking)
{
    Sync::MutexGuard guard(table_lock);
    const Slot* slot = FindSlot(table, descriptor);
    if (slot == nullptr)
    {
        return User::SyscallErrorBadDescriptor;
    }
    if (slot->file->kind != Kind::Framebuffer)
    {
        return User::SyscallErrorNotTerminal;
    }
    ++slot->file->references;
    *owner = slot->file;
    if (nonblocking != nullptr)
    {
        *nonblocking = slot->file->nonblocking;
    }
    return 0;
}

void DropFramebuffer(const void* owner)
{
    DropHold(const_cast<OpenFile*>(static_cast<const OpenFile*>(owner)));
}

uint64_t FindTerminal(Table* table, uint64_t descriptor, TerminalUse* use)
{
    Sync::MutexGuard guard(table_lock);
    const Slot* slot = FindSlot(table, descriptor);
    if (slot == nullptr)
    {
        return User::SyscallErrorBadDescriptor;
    }
    if (slot->file->kind != Kind::Terminal || slot->file->terminal == nullptr)
    {
        return User::SyscallErrorNotTerminal;
    }
    *use = {slot->file->terminal, slot->file->generation, slot->file->readable};
    return 0;
}

uint64_t FindTerminal(Table* table, uint64_t descriptor, Terminals::Terminal** terminal)
{
    TerminalUse use;
    const uint64_t found = FindTerminal(table, descriptor, &use);
    if (found == 0)
    {
        *terminal = use.terminal;
    }
    return found;
}

uint64_t FindTerminal(Table* table, uint64_t descriptor, TerminalUse* use, FileHold* hold)
{
    Sync::MutexGuard guard(table_lock);
    const Slot* slot = FindSlot(table, descriptor);
    if (slot == nullptr)
    {
        return User::SyscallErrorBadDescriptor;
    }
    if (slot->file->kind != Kind::Terminal || slot->file->terminal == nullptr)
    {
        return User::SyscallErrorNotTerminal;
    }
    *use = {slot->file->terminal, slot->file->generation, slot->file->readable};
    // The console is never freed, and has no pair to keep open.
    if (slot->file->pair != nullptr)
    {
        HoldAccess::Take(hold, slot->file);
    }
    return 0;
}

uint64_t FindTerminal(Table* table, uint64_t descriptor, Terminals::Terminal** terminal,
                      FileHold* hold)
{
    TerminalUse use;
    const uint64_t found = FindTerminal(table, descriptor, &use, hold);
    if (found == 0)
    {
        *terminal = use.terminal;
    }
    return found;
}

uint64_t FindPseudoTerminal(Table* table, uint64_t descriptor, PseudoTerminals::Pair** pair)
{
    Sync::MutexGuard guard(table_lock);
    const Slot* slot = FindSlot(table, descriptor);
    if (slot == nullptr)
    {
        return User::SyscallErrorBadDescriptor;
    }
    if (slot->file->kind != Kind::PseudoTerminalMaster)
    {
        return User::SyscallErrorNotTerminal;
    }
    *pair = slot->file->pair;
    return 0;
}

uint64_t FindLocalSocket(Table* table, uint64_t descriptor, FileHold* hold,
                         LocalSockets::Endpoint** endpoint, bool* nonblocking)
{
    Sync::MutexGuard guard(table_lock);
    const Slot* slot = FindSlot(table, descriptor);
    if (slot == nullptr)
    {
        return User::SyscallErrorBadDescriptor;
    }
    if (slot->file->kind != Kind::LocalSocket)
    {
        return User::SyscallErrorNotSocket;
    }
    if (nonblocking != nullptr)
    {
        *nonblocking = slot->file->nonblocking;
    }
    *endpoint = slot->file->local;
    HoldAccess::Take(hold, slot->file);
    return 0;
}

uint64_t Pin(Table* table, uint64_t descriptor, OpenFile** file)
{
    Sync::MutexGuard guard(table_lock);
    const Slot* slot = FindSlot(table, descriptor);
    if (slot == nullptr)
    {
        return User::SyscallErrorBadDescriptor;
    }
    // Only a local socket can hold a file in a queue, so refusing them rules out a queue that
    // holds itself; the framebuffer has one owner and is never shared.
    if (slot->file->kind == Kind::LocalSocket || slot->file->kind == Kind::Framebuffer)
    {
        return User::SyscallErrorInvalidArgument;
    }
    if (pinned_files >= User::MaximumInFlightDescriptors)
    {
        return User::SyscallErrorTooManyReferences;
    }
    // The pin takes the place of a descriptor too, so closing the last real one meanwhile revokes
    // nothing: the file is used again once it is installed.
    ++pinned_files;
    ++slot->file->references;
    ++slot->file->descriptors;
    *file = slot->file;
    return 0;
}

void Unpin(OpenFile* file)
{
    OpenFile* last = nullptr;
    {
        Sync::MutexGuard guard(table_lock);
        --pinned_files;
        last = ReleaseDescriptorLocked(file);
    }
    FinishClose(last);
}

uint64_t Install(Table* table, OpenFile* file, uint64_t flags)
{
    Sync::MutexGuard guard(table_lock);
    const uint64_t descriptor = FreeSlotLocked(table, 0);
    if (User::IsSyscallError(descriptor))
    {
        return descriptor;
    }
    --pinned_files;
    table->slots[descriptor] = {file, (flags & User::DescriptorCloseOnExec) != 0};
    return descriptor;
}

uint32_t PinnedCount()
{
    Sync::MutexGuard guard(table_lock);
    return pinned_files;
}

uint64_t FindSocket(Table* table, uint64_t descriptor, FileHold* hold, bool* nonblocking)
{
    Sync::MutexGuard guard(table_lock);
    const Slot* slot = FindSlot(table, descriptor);
    if (slot == nullptr)
    {
        return User::SyscallErrorBadDescriptor;
    }
    if (slot->file->kind != Kind::Socket)
    {
        return User::SyscallErrorNotSocket;
    }
    if (nonblocking != nullptr)
    {
        *nonblocking = slot->file->nonblocking;
    }
    HoldAccess::Take(hold, slot->file);
    return 0;
}

namespace
{

uint64_t SeekHeld(OpenFile* file, uint64_t offset, uint64_t whence) REQUIRES(held_volume)
{
    uint64_t origin = 0;
    if (whence == User::SeekFromCurrent)
    {
        origin = file->handle.offset;
    }
    else if (whence == User::SeekFromEnd)
    {
        origin = file->handle.size;
    }
    else if (whence != User::SeekFromStart)
    {
        return User::SyscallErrorInvalidArgument;
    }
    // Unsigned addition wraps like signed addition, so a negative offset moves backward.
    const auto distance = static_cast<int64_t>(offset);
    if (distance < 0 && static_cast<uint64_t>(-(distance + 1)) >= origin)
    {
        return User::SyscallErrorInvalidArgument;
    }
    const uint64_t target = origin + offset;
    return VFS::Seek(&file->handle, target) ? target : User::SyscallErrorInvalidArgument;
}

} // namespace

uint64_t Seek(Table* table, uint64_t descriptor, uint64_t offset, uint64_t whence)
{
    OpenFile* file = nullptr;
    {
        Sync::MutexGuard guard(table_lock);
        const Slot* slot = FindSlot(table, descriptor);
        if (slot == nullptr)
        {
            return User::SyscallErrorBadDescriptor;
        }
        if (slot->file->kind == Kind::Memory)
        {
            return User::SyscallErrorInvalidArgument;
        }
        if (slot->file->kind != Kind::File)
        {
            return User::SyscallErrorNotSeekable;
        }
        file = slot->file;
        ++file->references;
    }
    uint64_t result = 0;
    {
        const VolumeHold hold(DriverOf(file));
        result = SeekHeld(file, offset, whence);
    }
    DropHold(file);
    return result;
}

uint64_t Close(Table* table, uint64_t descriptor)
{
    OpenFile* closing = nullptr;
    {
        Sync::MutexGuard guard(table_lock);
        Slot* slot = FindSlot(table, descriptor);
        if (slot == nullptr)
        {
            return User::SyscallErrorBadDescriptor;
        }
        closing = DetachSlotLocked(slot);
    }
    FinishClose(closing);
    return 0;
}

namespace
{

uint64_t DuplicateLocked(Table* table, uint64_t descriptor, uint64_t target, uint64_t flags,
                         OpenFile** closing) REQUIRES(table_lock)
{
    const Slot* source = FindSlot(table, descriptor);
    if (source == nullptr)
    {
        return User::SyscallErrorBadDescriptor;
    }
    OpenFile* const file = source->file;
    const bool exact = (flags & User::DuplicateExact) != 0;
    if (target >= table->soft_limit)
    {
        return exact ? User::SyscallErrorBadDescriptor : User::SyscallErrorInvalidArgument;
    }
    uint64_t result = target;
    if (exact)
    {
        // As in dup2, the same descriptor stays as it is.
        if (target == descriptor)
        {
            return target;
        }
        const uint64_t grown = GrowLocked(table, target + 1);
        if (grown != 0)
        {
            return grown;
        }
        if (table->slots[target].file != nullptr)
        {
            *closing = DetachSlotLocked(&table->slots[target]);
        }
    }
    else
    {
        result = FreeSlotLocked(table, target);
        if (User::IsSyscallError(result))
        {
            return result;
        }
    }
    ++file->references;
    ++file->descriptors;
    table->slots[result] = {file, (flags & User::DuplicateCloseOnExec) != 0};
    return result;
}

} // namespace

uint64_t Duplicate(Table* table, uint64_t descriptor, uint64_t target, uint64_t flags)
{
    if ((flags & ~(User::DuplicateExact | User::DuplicateCloseOnExec)) != 0)
    {
        return User::SyscallErrorInvalidArgument;
    }
    OpenFile* closing = nullptr;
    uint64_t result = 0;
    {
        Sync::MutexGuard guard(table_lock);
        result = DuplicateLocked(table, descriptor, target, flags, &closing);
    }
    FinishClose(closing);
    return result;
}

uint64_t DescriptorFlags(Table* table, uint64_t descriptor, bool set, uint64_t value)
{
    if (set && (value & ~User::DescriptorCloseOnExec) != 0)
    {
        return User::SyscallErrorInvalidArgument;
    }
    Sync::MutexGuard guard(table_lock);
    Slot* slot = FindSlot(table, descriptor);
    if (slot == nullptr)
    {
        return User::SyscallErrorBadDescriptor;
    }
    if (set)
    {
        slot->close_on_exec = (value & User::DescriptorCloseOnExec) != 0;
    }
    return slot->close_on_exec ? User::DescriptorCloseOnExec : 0;
}

uint64_t StatusFlags(Table* table, uint64_t descriptor, bool set, uint64_t value)
{
    constexpr uint64_t Changeable = User::OpenAppend | User::OpenNonBlocking;
    if (set && (value & ~(Changeable | User::OpenRead | User::OpenWrite)) != 0)
    {
        return User::SyscallErrorInvalidArgument;
    }
    Sync::MutexGuard guard(table_lock);
    Slot* slot = FindSlot(table, descriptor);
    if (slot == nullptr)
    {
        return User::SyscallErrorBadDescriptor;
    }
    OpenFile* file = slot->file;
    if (set)
    {
        // Every process shares the console's open file, so one program's flags would change
        // everyone's; and terminal reads always wait.
        if (file->kind == Kind::Terminal)
        {
            if ((value & Changeable) != 0)
            {
                return User::SyscallErrorInvalidArgument;
            }
        }
        else
        {
            file->append = (value & User::OpenAppend) != 0;
            file->nonblocking = (value & User::OpenNonBlocking) != 0;
        }
    }
    return (file->readable ? User::OpenRead : 0) | (file->writable ? User::OpenWrite : 0) |
           (file->append ? User::OpenAppend : 0) | (file->nonblocking ? User::OpenNonBlocking : 0);
}

uint64_t CountOpen(const Table* table)
{
    Sync::MutexGuard guard(table_lock);
    return CountOpenLocked(table);
}

uint64_t CountOpenLocked(const Table* table)
{
    uint64_t count = 0;
    for (uint32_t descriptor = 0; descriptor < table->capacity; ++descriptor)
    {
        count += table->slots[descriptor].file != nullptr ? 1 : 0;
    }
    return count;
}

uint64_t Remove(const char* path, const Caller& caller)
{
    if (path == nullptr || caller.credentials == nullptr)
    {
        return User::SyscallErrorInvalidArgument;
    }
    Authorized authorized;
    const uint64_t walked = authorized.Enter(caller, path, VFS::Follow::NotLast, Want::RemoveFrom);
    if (walked != 0)
    {
        return walked;
    }
    path = authorized.Path();
    // No handle ever opens a link, so nothing can be using it.
    if (IsLink(path))
    {
        if (VFS::IsReadOnly(path))
        {
            return User::SyscallErrorReadOnly;
        }
        return VFS::Remove(path) ? 0 : VFS::LastError();
    }
    VFS::FileHandle handle;
    if (!VFS::Open(path, &handle))
    {
        return VFS::IsDirectory(path) ? User::SyscallErrorIsDirectory : NotFoundError(path);
    }
    const bool removable = VFS::IsTracked(handle);
    const bool busy = removable && InUse(VFS::KeyOf(handle));
    VFS::Close(&handle);
    if (!removable)
    {
        return User::SyscallErrorReadOnly;
    }
    if (busy)
    {
        return User::SyscallErrorBusy;
    }
    return VFS::Remove(path) ? 0 : VFS::LastError();
}

uint64_t ReadDirectory(const char* path, uint64_t index, User::DirectoryEntry* entry,
                       const Caller& caller)
{
    if (path == nullptr || entry == nullptr || index > UINT32_MAX || caller.credentials == nullptr)
    {
        return User::SyscallErrorInvalidArgument;
    }
    Authorized authorized;
    const uint64_t walked = authorized.Check(caller, path, VFS::Follow::All, Want::List);
    if (walked != 0)
    {
        return walked;
    }
    path = authorized.Path();
    if (!VFS::IsDirectory(path))
    {
        return MissingError(path);
    }
    const Memory::HeapObject<Filesystem::DirectoryEntry> found;
    if (!found)
    {
        return User::SyscallErrorNoMemory;
    }
    if (!VFS::ReadDirectory(path, static_cast<uint32_t>(index), &*found))
    {
        return NotFoundError(path);
    }
    static_assert(sizeof(entry->name) == sizeof(found->name));
    *entry = {};
    for (uint32_t offset = 0; offset < sizeof(entry->name) && found->name[offset] != '\0'; ++offset)
    {
        entry->name[offset] = found->name[offset];
    }
    entry->node = found->node;
    entry->size = found->size;
    entry->type = (found->type & User::ModeTypeMask) >> User::EntryTypeShift;
    return 0;
}

uint64_t CheckDirectory(const char* path, const Caller& caller)
{
    if (path == nullptr || caller.credentials == nullptr)
    {
        return User::SyscallErrorInvalidArgument;
    }
    Authorized authorized;
    const uint64_t walked = authorized.Enter(caller, path, VFS::Follow::All, Want::Search);
    if (walked != 0)
    {
        return walked;
    }
    return VFS::IsDirectory(authorized.Path()) ? 0 : MissingError(authorized.Path());
}

uint64_t ChangeDirectory(const char* path, char (&working_directory)[User::MaximumPathLength],
                         const Caller& caller)
{
    if (path == nullptr || caller.credentials == nullptr)
    {
        return User::SyscallErrorInvalidArgument;
    }
    // An unmount, which takes this lock too, sees either the old working directory or the new one.
    Sync::MutexGuard guard(namespace_lock);
    Authorized authorized;
    const uint64_t walked = authorized.Enter(caller, path, VFS::Follow::All, Want::Search);
    if (walked != 0)
    {
        return walked;
    }
    path = authorized.Path();
    if (!VFS::IsDirectory(path))
    {
        return MissingError(path);
    }
    uint64_t index = 0;
    for (; path[index] != '\0' && index + 1 < sizeof(working_directory); ++index)
    {
        working_directory[index] = path[index];
    }
    working_directory[index] = '\0';
    return 0;
}

uint64_t Mount(const char* source, const char* point, const char* type, const Caller& caller,
               Filesystem::MountMode mode)
{
    if (source == nullptr || point == nullptr || type == nullptr || caller.credentials == nullptr)
    {
        return User::SyscallErrorInvalidArgument;
    }
    Sync::MutexGuard guard(namespace_lock);
    Authorized authorized;
    const uint64_t walked = authorized.Check(caller, point, VFS::Follow::All, Want::Search);
    if (walked != 0)
    {
        return walked;
    }
    point = authorized.Path();
    if (!VFS::IsMountPoint(point))
    {
        if (!Exists(point))
        {
            if (!ParentExists(point))
            {
                return User::SyscallErrorNotFound;
            }
        }
        else if (!VFS::IsDirectory(point))
        {
            return User::SyscallErrorNotDirectory;
        }
    }
    return MountError(VFS::Mount(type, source, point, mode));
}

uint64_t Unmount(const char* point, WorkingDirectoryCheck in_use, const Caller& caller)
{
    if (point == nullptr || in_use == nullptr || caller.credentials == nullptr)
    {
        return User::SyscallErrorInvalidArgument;
    }
    Sync::MutexGuard guard(namespace_lock);
    Authorized authorized;
    const uint64_t walked = authorized.Check(caller, point, VFS::Follow::All, Want::Search);
    if (walked != 0)
    {
        return walked;
    }
    point = authorized.Path();
    if (!VFS::IsMountPoint(point))
    {
        return Exists(point) ? User::SyscallErrorInvalidArgument : User::SyscallErrorNotFound;
    }
    if (in_use(point))
    {
        return User::SyscallErrorBusy;
    }
    const VFS::MountResult result = VFS::Unmount(point);
    return result == VFS::MountResult::NotFound ? User::SyscallErrorInvalidArgument
                                                : MountError(result);
}

uint64_t Eject(const char* disk, WorkingDirectoryCheck in_use)
{
    if (disk == nullptr || in_use == nullptr)
    {
        return User::SyscallErrorInvalidArgument;
    }
    Sync::MutexGuard guard(namespace_lock);
    return MountError(VFS::EjectDisk(disk, in_use));
}

uint64_t Remount(const char* point, Filesystem::MountMode mode, const Caller& caller)
{
    if (point == nullptr || caller.credentials == nullptr)
    {
        return User::SyscallErrorInvalidArgument;
    }
    Sync::MutexGuard guard(namespace_lock);
    Authorized authorized;
    const uint64_t walked = authorized.Check(caller, point, VFS::Follow::All, Want::Search);
    if (walked != 0)
    {
        return walked;
    }
    point = authorized.Path();
    if (!VFS::IsMountPoint(point))
    {
        return Exists(point) ? User::SyscallErrorInvalidArgument : User::SyscallErrorNotFound;
    }
    // The count of open files and the change are one step: nothing opens a file in between.
    authorized.Hold();
    const Filesystem::Driver* mounted = VFS::MountedAt(point);
    VFS::OpenFiles open = {};
    {
        Sync::MutexGuard table_guard(table_lock);
        for (uint32_t index = 0; index < disk_file_count; ++index)
        {
            if (disk_files[index].key.filesystem == mounted)
            {
                open.any = true;
                open.writer = open.writer || disk_files[index].writer;
            }
        }
    }
    const VFS::MountResult result = VFS::Remount(point, mode, open);
    return result == VFS::MountResult::NotFound ? User::SyscallErrorInvalidArgument
                                                : MountError(result);
}

uint64_t MakeDirectory(const char* path, const Caller& caller, uint64_t mode)
{
    uint32_t mode_bits = 0;
    if (path == nullptr || caller.credentials == nullptr || !ModeBits(mode, 0777, &mode_bits))
    {
        return User::SyscallErrorInvalidArgument;
    }
    Authorized authorized;
    const uint64_t walked = authorized.Enter(caller, path, VFS::Follow::NotLast, Want::Lookup);
    if (walked != 0)
    {
        return walked;
    }
    path = authorized.Path();
    if (Exists(path))
    {
        return User::SyscallErrorExists;
    }
    if (const uint64_t denied = authorized.Also(Want::CreateIn); denied != 0)
    {
        return denied;
    }
    return VFS::MakeDirectory(path, CreationFor(caller, mode_bits)) ? 0 : CreateError(path);
}

uint64_t RemoveDirectory(const char* path, const Caller& caller)
{
    if (path == nullptr || caller.credentials == nullptr)
    {
        return User::SyscallErrorInvalidArgument;
    }
    Authorized authorized;
    const uint64_t walked = authorized.Enter(caller, path, VFS::Follow::NotLast, Want::RemoveFrom);
    if (walked != 0)
    {
        return walked;
    }
    const LastName last = LastNameOf(path);
    path = authorized.Path();
    if (!VFS::IsDirectory(path))
    {
        return MissingError(path);
    }
    // Linux's answers, before any other check.
    if (last != LastName::Plain)
    {
        return last == LastName::Dot ? User::SyscallErrorInvalidArgument
                                     : User::SyscallErrorNotEmpty;
    }
    if (VFS::IsReadOnly(path))
    {
        return User::SyscallErrorReadOnly;
    }
    if (VFS::IsMountPoint(path))
    {
        return User::SyscallErrorBusy;
    }
    if (!VFS::IsEmptyDirectory(path))
    {
        return User::SyscallErrorNotEmpty;
    }
    return VFS::RemoveDirectory(path) ? 0 : VFS::LastError();
}

uint64_t Rename(const char* from, const char* to, const Caller& caller)
{
    if (from == nullptr || to == nullptr || caller.credentials == nullptr)
    {
        return User::SyscallErrorInvalidArgument;
    }
    Authorized authorized;
    const uint64_t walked = authorized.EnterPair(caller, from, Want::RemoveFrom, to, Want::Lookup);
    if (walked != 0)
    {
        return walked;
    }
    const bool dot_name = LastNameOf(from) != LastName::Plain || LastNameOf(to) != LastName::Plain;
    from = authorized.Path();
    to = authorized.SecondPath();
    // Two volumes end in an error before any lock is taken; the checks before it run lock by lock.
    const bool same = authorized.SameVolume();
    if (!Exists(from))
    {
        return User::SyscallErrorNotFound;
    }
    // As Linux: "." and ".." name a directory in use, never an entry to move.
    if (dot_name)
    {
        return User::SyscallErrorBusy;
    }
    if (VFS::IsReadOnly(from) || VFS::IsReadOnly(to))
    {
        return User::SyscallErrorReadOnly;
    }
    if (VFS::IsMountPoint(from) || VFS::IsMountPoint(to) || VFS::HasMountInside(from))
    {
        return User::SyscallErrorBusy;
    }
    if (!same)
    {
        return User::SyscallErrorCrossDevice;
    }
    if (IsWithin(to, from))
    {
        return IsWithin(from, to) ? 0 : User::SyscallErrorInvalidArgument;
    }
    const bool directory = VFS::IsDirectory(from);
    VFS::FileKey source_key = {};
    if (!directory && !IsLink(from))
    {
        if (!FileKeyOf(from, &source_key))
        {
            return User::SyscallErrorReadOnly;
        }
        // A disk file's handles record where its directory entry is, which a rename moves.
        if (InUse(source_key))
        {
            return User::SyscallErrorBusy;
        }
    }
    VFS::FileInfo target = {};
    if (VFS::Stat(to, &target))
    {
        const uint32_t target_type = target.mode & User::ModeTypeMask;
        if (directory)
        {
            VFS::FileInfo source = {};
            if (target_type != User::ModeDirectory)
            {
                return User::SyscallErrorNotDirectory;
            }
            if (!VFS::Stat(from, &source))
            {
                return User::SyscallErrorNotFound;
            }
            if (target.node != source.node && !VFS::IsEmptyDirectory(to))
            {
                return User::SyscallErrorNotEmpty;
            }
        }
        else if (target_type == User::ModeDirectory)
        {
            return User::SyscallErrorIsDirectory;
        }
        else if (target_type != User::ModeSymbolicLink)
        {
            VFS::FileKey target_key = {};
            if (FileKeyOf(to, &target_key) && target_key != source_key && InUse(target_key))
            {
                return User::SyscallErrorBusy;
            }
        }
    }
    if (VFS::Rename(from, to, MayReserve(caller)))
    {
        return 0;
    }
    return ParentExists(to) ? VFS::LastError() : User::SyscallErrorNotFound;
}

uint64_t Stat(const char* path, User::FileStatus* status, const Caller& caller)
{
    return StatPath(path, status, VFS::Follow::All, caller);
}

uint64_t LinkStat(const char* path, User::FileStatus* status, const Caller& caller)
{
    return StatPath(path, status, VFS::Follow::NotLast, caller);
}

uint64_t ReadLink(const char* path, char* buffer, uint64_t capacity, const Caller& caller)
{
    if (path == nullptr || buffer == nullptr || capacity == 0 || caller.credentials == nullptr)
    {
        return User::SyscallErrorInvalidArgument;
    }
    Authorized authorized;
    const uint64_t walked = authorized.Enter(caller, path, VFS::Follow::NotLast, Want::Stat);
    if (walked != 0)
    {
        return walked;
    }
    path = authorized.Path();
    if (!IsLink(path))
    {
        return Exists(path) ? User::SyscallErrorInvalidArgument : User::SyscallErrorNotFound;
    }
    const auto limit = static_cast<uint32_t>(capacity < UINT32_MAX ? capacity : UINT32_MAX);
    uint32_t length = 0;
    if (!VFS::ReadLink(path, buffer, limit, &length))
    {
        return User::SyscallErrorInputOutput;
    }
    return length < limit ? length : limit;
}

uint64_t SymbolicLink(const char* target, const char* path, const Caller& caller)
{
    if (target == nullptr || path == nullptr || caller.credentials == nullptr)
    {
        return User::SyscallErrorInvalidArgument;
    }
    if (target[0] == '\0')
    {
        return User::SyscallErrorNotFound;
    }
    Authorized authorized;
    const uint64_t walked = authorized.Enter(caller, path, VFS::Follow::NotLast, Want::Lookup);
    if (walked != 0)
    {
        return walked;
    }
    path = authorized.Path();
    const uint64_t refused = NewNameError(path, Filesystem::LinkKind::Symbolic);
    if (refused != 0)
    {
        return refused;
    }
    if (const uint64_t denied = authorized.Also(Want::CreateIn); denied != 0)
    {
        return denied;
    }
    return VFS::SymbolicLink(path, target, CreationFor(caller, 0777)) ? 0 : VFS::LastError();
}

uint64_t Link(const char* from, const char* to, const Caller& caller)
{
    if (from == nullptr || to == nullptr || caller.credentials == nullptr)
    {
        return User::SyscallErrorInvalidArgument;
    }
    Authorized authorized;
    const uint64_t walked = authorized.EnterPair(caller, from, Want::Lookup, to, Want::Lookup);
    if (walked != 0)
    {
        return walked;
    }
    from = authorized.Path();
    to = authorized.SecondPath();
    const bool same = authorized.SameVolume();
    if (!Exists(from))
    {
        return User::SyscallErrorNotFound;
    }
    if (Exists(to))
    {
        return User::SyscallErrorExists;
    }
    if (!ParentExists(to))
    {
        return User::SyscallErrorNotFound;
    }
    if (!same)
    {
        return User::SyscallErrorCrossDevice;
    }
    if (VFS::IsDirectory(from))
    {
        return User::SyscallErrorNotPermitted;
    }
    const uint64_t refused = NewNameError(to, Filesystem::LinkKind::Hard);
    if (refused != 0)
    {
        return refused;
    }
    return VFS::Link(from, to, MayReserve(caller)) ? 0 : VFS::LastError();
}

uint64_t ChangeMode(const char* path, uint64_t mode, uint64_t flags, const Caller& caller)
{
    if (path == nullptr || caller.credentials == nullptr || (flags & ~User::ChangeNoFollow) != 0 ||
        mode > User::ModePermissionMask)
    {
        return User::SyscallErrorInvalidArgument;
    }
    Authorized authorized;
    const uint64_t walked = authorized.Enter(
        caller, path, (flags & User::ChangeNoFollow) != 0 ? VFS::Follow::NotLast : VFS::Follow::All,
        Want::Stat);
    if (walked != 0)
    {
        return walked;
    }
    path = authorized.Path();
    VFS::FileInfo info;
    if (!VFS::Stat(path, &info))
    {
        return NotFoundError(path);
    }
    const uint32_t type = info.mode & User::ModeTypeMask;
    if (type == User::ModeSymbolicLink)
    {
        return User::SyscallErrorOperationNotSupported;
    }
    const uint64_t refused = AttributeError(path, caller, info);
    if (refused != 0)
    {
        return refused;
    }
    const bool regular = type == User::ModeRegular;
    uint32_t bits = static_cast<uint32_t>(mode);
    if (!regular)
    {
        bits &= 01777;
    }
    if ((bits & 02000) != 0 && caller.credentials->user != 0 &&
        !Security::InGroup(*caller.credentials, info.group))
    {
        return User::SyscallErrorNotPermitted;
    }
    // One open writer excludes everyone, so a file that has no bits while it is written keeps
    // none: they may not come back under it.
    const uint32_t added = bits & 06000 & ~info.mode;
    VFS::FileKey key = {};
    if (added != 0 && FileKeyOf(path, &key) && HasWriter(key))
    {
        return User::SyscallErrorBusy;
    }
    Filesystem::AttributeChange change;
    change.mode = bits;
    return VFS::SetAttributes(path, change) ? 0 : VFS::LastError();
}

uint64_t ChangeOwner(const char* path, uint64_t ids, uint64_t flags, const Caller& caller)
{
    if (path == nullptr || caller.credentials == nullptr || (flags & ~User::ChangeNoFollow) != 0)
    {
        return User::SyscallErrorInvalidArgument;
    }
    const auto user = static_cast<uint32_t>(ids);
    const auto group = static_cast<uint32_t>(ids >> 32);
    Authorized authorized;
    const uint64_t walked = authorized.Enter(
        caller, path, (flags & User::ChangeNoFollow) != 0 ? VFS::Follow::NotLast : VFS::Follow::All,
        Want::Stat);
    if (walked != 0)
    {
        return walked;
    }
    path = authorized.Path();
    VFS::FileInfo info;
    if (!VFS::Stat(path, &info))
    {
        return NotFoundError(path);
    }
    const uint64_t refused = AttributeError(path, caller, info);
    if (refused != 0)
    {
        return refused;
    }
    const bool set_user = user != User::KeepId;
    const bool set_group = group != User::KeepId;
    if (!set_user && !set_group)
    {
        return 0;
    }
    const Security::Credentials& credentials = *caller.credentials;
    if (credentials.user != 0 &&
        ((set_user && user != info.owner) || (set_group && !Security::InGroup(credentials, group))))
    {
        return User::SyscallErrorNotPermitted;
    }
    Filesystem::AttributeChange change;
    if (set_user)
    {
        change.owner = user;
    }
    if (set_group)
    {
        change.group = group;
    }
    // The ids and the dropped bits go in one write, so no crash leaves the new owner with them.
    if ((info.mode & User::ModeTypeMask) == User::ModeRegular)
    {
        change.mode = info.mode & 01777;
    }
    return VFS::SetAttributes(path, change) ? 0 : VFS::LastError();
}

uint64_t ResolvePath(const char* path, char* buffer, uint64_t capacity, const Caller& caller)
{
    if (path == nullptr || buffer == nullptr || caller.credentials == nullptr)
    {
        return User::SyscallErrorInvalidArgument;
    }
    Authorized authorized;
    const uint64_t walked = authorized.Check(caller, path, VFS::Follow::All, Want::Stat);
    if (walked != 0)
    {
        return walked;
    }
    if (!Exists(authorized.Path()))
    {
        return User::SyscallErrorNotFound;
    }
    uint64_t length = 0;
    while (authorized.Path()[length] != '\0')
    {
        ++length;
    }
    if (length >= capacity)
    {
        return User::SyscallErrorRange;
    }
    for (uint64_t index = 0; index <= length; ++index)
    {
        buffer[index] = authorized.Path()[index];
    }
    return length;
}

uint64_t StatDescriptor(Table* table, uint64_t descriptor, User::FileStatus* status)
{
    if (status == nullptr)
    {
        return User::SyscallErrorInvalidArgument;
    }
    OpenFile* file = nullptr;
    {
        Sync::MutexGuard guard(table_lock);
        const Slot* slot = FindSlot(table, descriptor);
        if (slot == nullptr)
        {
            return User::SyscallErrorBadDescriptor;
        }
        file = slot->file;
        switch (file->kind)
        {
        case Kind::Terminal:
            *status = UnmountedStatus(
                file->terminal != nullptr ? StaticIdentityLocked(file->terminal) : file->identity,
                User::ModeCharacterDevice | TerminalMode, User::FileType::Terminal, 0, false);
            return 0;
        case Kind::Pipe:
            *status =
                UnmountedStatus(file->identity, User::ModeFifo | PipeMode, User::FileType::Pipe,
                                Pipes::Buffered(file->pipe), !file->writable);
            return 0;
        case Kind::Socket:
        case Kind::LocalSocket:
            *status = UnmountedStatus(file->identity, User::ModeSocket | SocketMode,
                                      User::FileType::Socket, 0, false);
            return 0;
        case Kind::PseudoTerminalMaster:
            *status = UnmountedStatus(StaticIdentityLocked(file->pair),
                                      User::ModeCharacterDevice | TerminalMode,
                                      User::FileType::Device, 0, false);
            return 0;
        case Kind::Framebuffer:
            *status = UnmountedStatus(file->identity, User::ModeCharacterDevice | FramebufferMode,
                                      User::FileType::Device, 0, false);
            return 0;
        case Kind::PointerEvents:
            *status = UnmountedStatus(file->identity, User::ModeCharacterDevice | PointerMode,
                                      User::FileType::Device, 0, false);
            return 0;
        case Kind::Memory:
            *status = UnmountedStatus(file->identity, User::ModeRegular | MemoryObjectMode,
                                      User::FileType::Regular,
                                      Memory::ObjectPages(file->object) * Memory::PageSize, false);
            return 0;
        case Kind::File:
        case Kind::None:
            break;
        }
        ++file->references;
    }
    uint64_t result = 0;
    {
        const VolumeHold hold(DriverOf(file));
        VFS::FileInfo info;
        if (VFS::StatOpen(file->handle, &info))
        {
            *status = ToFileStatus(info, !VFS::IsWritable(file->handle));
        }
        else
        {
            result = User::SyscallErrorFailed;
        }
    }
    DropHold(file);
    return result;
}

uint64_t SyncAll()
{
    return VFS::SyncAll() ? 0 : User::SyscallErrorInputOutput;
}

uint64_t SyncPeriodic()
{
    return VFS::SyncPeriodic() ? 0 : User::SyscallErrorInputOutput;
}

// Held until the machine stops, so nothing writes to the disk after it.
bool Quiesce() NO_THREAD_SAFETY_ANALYSIS
{
    namespace_lock.Lock();
    const bool detached = VFS::DetachAll(true);
    table_lock.Lock();
    return detached;
}

void CloseAll(Table* table)
{
    if (table == nullptr)
    {
        return;
    }
    for (uint32_t descriptor = 0;; ++descriptor)
    {
        OpenFile* closing = nullptr;
        {
            Sync::MutexGuard guard(table_lock);
            if (descriptor >= table->capacity)
            {
                break;
            }
            if (table->slots[descriptor].file != nullptr)
            {
                closing = DetachSlotLocked(&table->slots[descriptor]);
            }
        }
        FinishClose(closing);
    }
    Sync::MutexGuard guard(table_lock);
    if (table->slots != nullptr)
    {
        Memory::Deallocate(table->slots);
    }
    table->slots = nullptr;
    table->capacity = 0;
}

#ifdef FEATHEROS_HOST_TEST
bool ResetDiskFileTable()
{
    Sync::MutexGuard guard(table_lock);
    if (disk_file_count != 0)
    {
        return false;
    }
    if (disk_files != nullptr)
    {
        Memory::Deallocate(disk_files);
    }
    disk_files = nullptr;
    disk_file_capacity = 0;
    return true;
}

namespace Testing
{

void* HoldVolume(const char* path)
{
    return new VolumeHold(CountedMount{VFS::AcquireMount(path)});
}

void ReleaseVolume(void* hold)
{
    delete static_cast<VolumeHold*>(hold);
}

void LockTable()
{
    table_lock.Lock();
}

void UnlockTable()
{
    table_lock.Unlock();
}

void SetPauseHook(PauseHook hook)
{
    pause_hook = hook;
}

} // namespace Testing
#endif

ProgramFile::~ProgramFile()
{
    if (!open)
    {
        return;
    }
    const VolumeHold hold(handle.driver);
    if (tracked)
    {
        Sync::MutexGuard guard(table_lock);
        DropUse(VFS::KeyOf(handle), false);
    }
    VFS::Close(&handle);
}

uint64_t ProgramFile::Open(const char* path, const Caller& caller)
{
    if (path == nullptr || open || caller.credentials == nullptr)
    {
        return User::SyscallErrorInvalidArgument;
    }
    Authorized authorized;
    const uint64_t walked = authorized.Enter(caller, path, VFS::Follow::All, Want::Stat);
    if (walked != 0)
    {
        return walked;
    }
    path = authorized.Path();
    if (!VFS::Open(path, &handle))
    {
        return VFS::IsDirectory(path) ? User::SyscallErrorIsDirectory : NotFoundError(path);
    }
    if (VFS::IsDevice(handle) || handle.size == 0)
    {
        VFS::Close(&handle);
        return User::SyscallErrorNotExecutable;
    }
    if (VFS::IsTracked(handle))
    {
        uint64_t added = 0;
        {
            Sync::MutexGuard guard(table_lock);
            added = AddUse(VFS::KeyOf(handle), false);
        }
        if (User::IsSyscallError(added))
        {
            VFS::Close(&handle);
            return added;
        }
        tracked = true;
    }
    open = true;
    return 0;
}

uint64_t ProgramFile::Size() const
{
    return open ? handle.size : 0;
}

bool ProgramFile::ReadAt(uint64_t offset, void* buffer, uint64_t size)
{
    if (!open || offset > handle.size || size > handle.size - offset)
    {
        return false;
    }
    const VolumeHold hold(handle.driver);
    uint64_t bytes_read = 0;
    return VFS::Seek(&handle, offset) && VFS::Read(&handle, buffer, size, &bytes_read) &&
           bytes_read == size;
}

} // namespace FeatherOS::Files
