#include "vfs.h"

#include "drivers.h"
#include "initramfs.h"
#include "mount_table.h"
#include "procfs.h"
#include "tmpfs.h"
#include "type_registry.h"

#include "kernel/klogger.h"
#include "kernel/scheduler.h"
#include "kernel/storage/disk.h"
#include "kernel/string/format.h"
#include "kernel/sync/mutex.h"
#include "kernel/sync/spinlock.h"

#include <algorithm>
#include <array>
#include <string_view>

namespace FeatherOS::VFS
{
namespace
{

using Filesystem::Driver;

constexpr char SystemPoint[] = "/system";
constexpr uint32_t RootDirectoryMode = 0755;
constexpr uint64_t RootSerialNumber = 1;
constexpr char RamRootType[] = "tmpfs";
constexpr char RamRootSource[] = "root";

struct BuiltIn
{
    const char* type;
    const char* source;
    const char* point;
    Driver& (*driver)();
};

constexpr BuiltIn BuiltIns[] = {
    {"initramfs", "initramfs", "/system", Filesystem::Drivers::System},
    {"tmpfs", "etc", "/etc", Filesystem::Drivers::Etc},
    {"devfs", "devfs", "/dev", Filesystem::Drivers::Devices},
    {"procfs", "procfs", "/proc", Filesystem::Drivers::Proc},
    {"tmpfs", "tmp", "/tmp", Filesystem::Drivers::Tmp},
};

// Held only while the tables are read or changed, never across a driver call, since drivers wait
// for the disk. Mount users keep a driver from being unmounted meanwhile (see MountTable).
constinit Sync::SpinLock mount_lock;
constinit MountTable mounts GUARDED_BY(mount_lock);
constinit TypeRegistry types GUARDED_BY(mount_lock);

static_assert(TypeRegistry::Capacity >= sizeof(BuiltIns) / sizeof(BuiltIns[0]) +
                                            Filesystem::Drivers::MaximumVolumes +
                                            Filesystem::Drivers::MaximumOtherVolumes);

bool Refuse(uint64_t error)
{
    Scheduler::CurrentLocal().filesystem_error = error;
    return false;
}

// Runs under the driver's volume lock, which LastError needs.
bool Changed(Driver* driver, bool done)
{
    driver->RefreshMode();
    if (!done)
    {
        Scheduler::CurrentLocal().filesystem_error = driver->LastError();
    }
    return done;
}

Sync::VolumeMutex* LockOf(Driver* driver)
{
    return driver != nullptr ? &driver->VolumeLock() : nullptr;
}

// Holds a driver's volume lock unless the task has it already, for one call or a few.
class Held
{
public:
    explicit Held(Driver* driver) : hold(LockOf(driver)) {}

private:
    Sync::VolumeHoldBase hold;
};

// A change to inner, a path on driver: a mount point itself cannot be changed.
bool MayChange(const Driver* driver, const char* inner)
{
    if (driver == nullptr)
    {
        return Refuse(User::SyscallErrorNotFound);
    }
    if (driver->Dead())
    {
        return Refuse(User::SyscallErrorInputOutput);
    }
    if (driver->IsMountedReadOnly())
    {
        return Refuse(User::SyscallErrorReadOnly);
    }
    return *inner != '\0' || Refuse(User::SyscallErrorBusy);
}

// The bare names kernel code uses ("init") name files in /system.
Driver* AcquireLocked(const char* path, const char** inner) REQUIRES(mount_lock)
{
    if (path[0] == '/')
    {
        return mounts.Acquire(path, inner);
    }
    if (path[0] == '\0')
    {
        return nullptr;
    }
    *inner = path;
    return mounts.AcquirePoint(SystemPoint);
}

void Release(const Driver* driver)
{
    if (driver != nullptr)
    {
        Sync::SpinLockGuard guard(mount_lock);
        mounts.Release(driver);
    }
}

// The driver for a path, kept from being unmounted while this lives.
class MountUse
{
public:
    Driver* driver = nullptr;
    const char* inner = nullptr;

protected:
    explicit MountUse(const char* path)
    {
        Sync::SpinLockGuard guard(mount_lock);
        driver = AcquireLocked(path, &inner);
    }
    ~MountUse()
    {
        Release(driver);
    }
    MountUse(const MountUse&) = delete;
    MountUse& operator=(const MountUse&) = delete;
};

// The driver for a path, kept from being unmounted and locked while this lives; the lock goes
// first.
class Use : public MountUse
{
public:
    explicit Use(const char* path) : MountUse(path), hold(driver) {}

    // For a handle, which holds the mount until Close.
    void Keep()
    {
        driver = nullptr;
    }

private:
    Held hold;
};

// "/" exists even with nothing mounted there, since it holds the other mount points.
bool IsRoot(const char* path)
{
    if (path[0] != '/')
    {
        return false;
    }
    while (*path == '/')
    {
        ++path;
    }
    return *path == '\0';
}

bool HasSize(const FileHandle& file)
{
    return !file.driver->Attributes().devices;
}

uint64_t DeviceOf(const Driver* driver)
{
    Sync::SpinLockGuard guard(mount_lock);
    return mounts.DeviceOf(driver);
}

void CopyText(char* destination, size_t capacity, const char* source)
{
    size_t index = 0;
    for (; source[index] != '\0' && index + 1 < capacity; ++index)
    {
        destination[index] = source[index];
    }
    destination[index] = '\0';
}

// A volume mounted somewhere other than "/" keeps its core; the others are opened again from the
// disk or forgotten.
bool KeepsVolume(const Filesystem::CoreDriver& driver)
{
    Sync::SpinLockGuard guard(mount_lock);
    return mounts.Holds(&driver) && mounts.Find("/") != &driver;
}

// Registered under its partition's name, such as vda2, for mount; forgotten when the disk has no
// such volume.
void RegisterVolumeLocked(Filesystem::CoreDriver& driver) REQUIRES(mount_lock)
{
    types.Unregister(&driver);
    const char* const type = driver.TypeName();
    const char* const source = Filesystem::Drivers::SourceOf(&driver);
    if (type != nullptr && source != nullptr)
    {
        types.Register(type, source, &driver);
    }
}

const char* StripDevicePrefix(const char* source)
{
    constexpr std::string_view Prefix = "/dev/";
    return std::string_view(source).starts_with(Prefix) ? source + Prefix.size() : source;
}

MountResult FindMountableLocked(const char* type, const char* source, const char* point,
                                Driver** driver) REQUIRES(mount_lock)
{
    switch (types.Find(type, source, driver))
    {
    case TypeRegistry::Lookup::UnknownType:
        return MountResult::UnknownType;
    case TypeRegistry::Lookup::UnknownSource:
        return MountResult::NotFound;
    case TypeRegistry::Lookup::Found:
        break;
    }
    const Filesystem::CoreDriver* const volume = Filesystem::Drivers::VolumeOf(*driver);
    if (volume != nullptr && (volume->Dead() || volume->Ejecting()))
    {
        return MountResult::NoDevice;
    }
    if (!MountTable::IsValidPoint(point))
    {
        return MountResult::Invalid;
    }
    if (mounts.Find(point) != nullptr || mounts.Holds(*driver))
    {
        return MountResult::Busy;
    }
    return mounts.Count() == MountTable::Capacity ? MountResult::Full : MountResult::Done;
}

} // namespace

Driver* Locate(const char* path, const char** inner)
{
    Sync::SpinLockGuard guard(mount_lock);
    if (path[0] == '/')
    {
        return mounts.Resolve(path, inner);
    }
    *inner = path;
    return path[0] == '\0' ? nullptr : mounts.Find(SystemPoint);
}

Driver* AcquireMount(const char* path)
{
    if (path == nullptr)
    {
        return nullptr;
    }
    const char* inner = nullptr;
    Sync::SpinLockGuard guard(mount_lock);
    return AcquireLocked(path, &inner);
}

void ReleaseMount(const Driver* driver)
{
    Release(driver);
}

bool MountBuiltIn()
{
    Sync::SpinLockGuard guard(mount_lock);
    for (const BuiltIn& built_in : BuiltIns)
    {
        Driver* driver = &built_in.driver();
        if (!types.Register(built_in.type, built_in.source, driver))
        {
            return false;
        }
        // None of these drivers waits in PrepareMount.
        if (!mounts.Holds(driver) && (!driver->PrepareMount(Filesystem::MountMode::ReadWrite) ||
                                      !mounts.Add(built_in.point, driver)))
        {
            return false;
        }
    }
    return true;
}

size_t ChooseRoot(const size_t* partitions, size_t count, size_t requested)
{
    size_t chosen = NoRoot;
    for (size_t index = 0; index < count; ++index)
    {
        if (partitions[index] == 0)
        {
            continue;
        }
        if (requested != 0)
        {
            if (partitions[index] == requested)
            {
                return index;
            }
        }
        else if (chosen == NoRoot || partitions[index] < partitions[chosen])
        {
            chosen = index;
        }
    }
    return chosen;
}

bool MountBlockDevice(size_t requested, bool* honored)
{
    namespace Drivers = Filesystem::Drivers;
    constexpr size_t Count = Drivers::MaximumVolumes;
    std::array<FeatherDisk::Partition::Range, Count> ranges{};
    const size_t found = Drivers::FindPartitions(ranges);
    // Every volume that is not kept goes first, so no stale range makes a new volume look
    // overlapped.
    for (size_t number = 1; number <= Count; ++number)
    {
        if (!KeepsVolume(*Drivers::Volume(number)))
        {
            Held held(Drivers::Volume(number));
            Drivers::ForgetVolume(number);
        }
    }
    for (size_t number = 1; number <= Count; ++number)
    {
        if (KeepsVolume(*Drivers::Volume(number)))
        {
            continue;
        }
        const auto range = std::find_if(ranges.begin(), ranges.begin() + found,
                                        [number](const FeatherDisk::Partition::Range& candidate)
                                        { return candidate.number == number; });
        Held held(Drivers::Volume(number));
        if (range == ranges.begin() + found || !Drivers::OpenVolume(*range))
        {
            Drivers::ForgetVolume(number);
        }
    }
    size_t partitions[Count];
    const auto number_volumes = [&](size_t skipped)
    {
        for (size_t index = 0; index < Count; ++index)
        {
            partitions[index] =
                index + 1 == skipped ? 0 : Drivers::Volume(index + 1)->PartitionNumber();
        }
    };
    number_volumes(0);
    // A volume that refuses writes is mounted read-only instead.
    size_t chosen = ChooseRoot(partitions, Count, requested);
    const auto prepare = [&partitions](size_t index)
    {
        Filesystem::CoreDriver* const volume = Drivers::Volume(partitions[index]);
        const Held held(volume);
        return volume->PrepareMount(Filesystem::MountMode::ReadWrite);
    };
    const auto forget = [&partitions](size_t index)
    {
        Filesystem::CoreDriver* const volume = Drivers::Volume(partitions[index]);
        const Held held(volume);
        Drivers::ForgetVolume(partitions[index]);
    };
    bool prepared = chosen != NoRoot && prepare(chosen);
    if (honored != nullptr)
    {
        *honored = requested == 0 || prepared;
    }
    if (chosen != NoRoot && !prepared)
    {
        // A failed reopen forgets the volume.
        forget(chosen);
        number_volumes(0);
    }
    if (requested != 0 && !prepared)
    {
        chosen = ChooseRoot(partitions, Count, 0);
        prepared = chosen != NoRoot && prepare(chosen);
        if (chosen != NoRoot && !prepared)
        {
            forget(chosen);
        }
    }
    Filesystem::CoreDriver* const root =
        prepared && chosen != NoRoot ? Drivers::Volume(partitions[chosen]) : nullptr;
    Sync::SpinLockGuard guard(mount_lock);
    for (size_t number = 1; number <= Count; ++number)
    {
        RegisterVolumeLocked(*Drivers::Volume(number));
    }
    const char* type = nullptr;
    const char* source = nullptr;
    const bool usable = root != nullptr && types.Describe(root, &type, &source);
    Driver* mounted = mounts.Find("/");
    const bool was_replaceable =
        Drivers::VolumeOf(mounted) != nullptr || mounted == &Drivers::RamRoot();
    if (was_replaceable && (!usable || mounted != root))
    {
        mounts.Remove("/");
        mounted = nullptr;
    }
    return usable && (mounted == root || mounts.Add("/", root));
}

bool MountRamRoot()
{
    Driver* const driver = &Filesystem::Drivers::RamRoot();
    {
        Sync::SpinLockGuard guard(mount_lock);
        const Driver* const mounted = mounts.Find("/");
        if (mounted != driver)
        {
            if (mounted != nullptr)
            {
                mounts.Remove("/");
            }
            if (!types.Register(RamRootType, RamRootSource, driver) ||
                !driver->PrepareMount(Filesystem::MountMode::ReadWrite) || !mounts.Add("/", driver))
            {
                return false;
            }
        }
    }
    return IsDirectory("/home") || MakeDirectory("/home");
}

bool LoadEtc()
{
    char name[Initramfs::NameCapacity];
    Initramfs::File archive_file;
    for (uint32_t index = 0; Initramfs::ReadDirectory("etc", index, name, &archive_file); ++index)
    {
        uint32_t node;
        uint64_t written;
        if ((!Tmpfs::Create(Tmpfs::Root::Etc, name, &node) &&
             !(Tmpfs::Open(Tmpfs::Root::Etc, name, &node) && Tmpfs::Truncate(node, 0))) ||
            !Tmpfs::Write(node, 0, archive_file.data, archive_file.size, &written))
        {
            return false;
        }
    }
    return true;
}

bool UseRootEtc()
{
    const char* type = nullptr;
    const char* source = nullptr;
    bool read_only = true;
    if (!DescribeRoot(&type, &source, &read_only) || read_only)
    {
        return false;
    }
    Driver* const ram_copy = &Filesystem::Drivers::Etc();
    bool was_mounted = false;
    {
        Sync::SpinLockGuard guard(mount_lock);
        was_mounted = mounts.Find("/etc") == ram_copy && mounts.Remove("/etc");
    }
    bool done = IsDirectory("/etc") || MakeDirectory("/etc");
    char name[Initramfs::NameCapacity];
    Initramfs::File archive_file;
    for (uint32_t index = 0; done && Initramfs::ReadDirectory("etc", index, name, &archive_file);
         ++index)
    {
        char path[sizeof("/etc/") + Initramfs::NameCapacity];
        CopyText(path, sizeof(path), "/etc/");
        CopyText(path + sizeof("/etc/") - 1, Initramfs::NameCapacity, name);
        FileInfo info;
        if (Stat(path, &info))
        {
            continue;
        }
        FileHandle file{};
        uint64_t written = 0;
        done =
            Create(path, &file) && (Write(&file, archive_file.data, archive_file.size, &written) &&
                                    written == archive_file.size);
        Close(&file);
    }
    if (!done && was_mounted)
    {
        Sync::SpinLockGuard guard(mount_lock);
        mounts.Add("/etc", ram_copy);
    }
    return done;
}

void RegisterVolume(Filesystem::CoreDriver& driver)
{
    Sync::SpinLockGuard guard(mount_lock);
    RegisterVolumeLocked(driver);
}

bool RegisterVolume(Filesystem::Driver& driver, const char* type, const char* source)
{
    Sync::SpinLockGuard guard(mount_lock);
    types.Unregister(&driver);
    return types.Register(type, source, &driver);
}

bool UnregisterVolumeIfUnmounted(const Filesystem::Driver* driver)
{
    Sync::SpinLockGuard guard(mount_lock);
    if (mounts.Holds(driver))
    {
        return false;
    }
    types.Unregister(driver);
    return true;
}

MountResult Mount(const char* type, const char* source, const char* point,
                  Filesystem::MountMode mode)
{
    if (type == nullptr || source == nullptr || point == nullptr)
    {
        return MountResult::Invalid;
    }
    source = StripDevicePrefix(source);
    Driver* driver = nullptr;
    MountResult first;
    {
        Sync::SpinLockGuard guard(mount_lock);
        first = FindMountableLocked(type, source, point, &driver);
    }
    if (first != MountResult::Done)
    {
        const bool unknown = first == MountResult::NotFound || first == MountResult::UnknownType;
        return unknown && Filesystem::Drivers::SourceOnEjectedDisk(source) ? MountResult::NoDevice
                                                                           : first;
    }
    // Reopening a disk filesystem waits for the disk, so it runs outside the table's lock, under
    // the volume's; the table is checked again after.
    bool prepared = false;
    {
        const Held held(driver);
        prepared = driver->PrepareMount(mode);
    }
    if (!prepared)
    {
        return MountResult::Failed;
    }
    Sync::SpinLockGuard guard(mount_lock);
    const MountResult found = FindMountableLocked(type, source, point, &driver);
    if (found != MountResult::Done)
    {
        return found;
    }
    return mounts.Add(point, driver) ? MountResult::Done : MountResult::Invalid;
}

MountResult Unmount(const char* point)
{
    Driver* driver = nullptr;
    {
        Sync::SpinLockGuard guard(mount_lock);
        const MountResult begun = mounts.BeginUnmount(point, &driver);
        if (begun != MountResult::Done)
        {
            return begun;
        }
    }
    bool detached = false;
    {
        const Held held(driver);
        detached = driver->Detach();
    }
    {
        Sync::SpinLockGuard guard(mount_lock);
        if (!detached)
        {
            mounts.CancelUnmount(point);
            return MountResult::Failed;
        }
        mounts.FinishUnmount(point);
    }
    Filesystem::Drivers::Unmounted(driver);
    return MountResult::Done;
}

namespace
{

constinit KLogger logger;

struct DiskMounts
{
    Driver* drivers[MountTable::Capacity];
    size_t count;
};

bool PointOfLocked(const Driver* driver, char (&point)[Path::MaximumLength]) REQUIRES(mount_lock)
{
    for (uint32_t index = 0; index < MountTable::Capacity; ++index)
    {
        const char* name = nullptr;
        Driver* candidate = nullptr;
        if (!mounts.At(index, &name, &candidate))
        {
            break;
        }
        if (candidate == driver)
        {
            std::copy(name, name + std::char_traits<char>::length(name) + 1, point);
            return true;
        }
    }
    return false;
}

void CollectDiskMounts(const Storage::Disk& disk, DiskMounts* found)
{
    found->count = 0;
    Sync::SpinLockGuard guard(mount_lock);
    for (uint32_t index = 0; index < MountTable::Capacity; ++index)
    {
        const char* point = nullptr;
        Driver* driver = nullptr;
        if (!mounts.At(index, &point, &driver))
        {
            break;
        }
        const Filesystem::CoreDriver* const volume = Filesystem::Drivers::VolumeOf(driver);
        Filesystem::CoreDriver::Summary summary;
        if (volume != nullptr && volume->Summarize(disk, &summary))
        {
            found->drivers[found->count++] = driver;
        }
    }
}

bool BeginAll(const DiskMounts& found, char (&point)[Path::MaximumLength])
{
    Sync::SpinLockGuard guard(mount_lock);
    for (size_t index = 0; index < found.count; ++index)
    {
        Driver* driver = nullptr;
        if (PointOfLocked(found.drivers[index], point) &&
            mounts.BeginUnmount(point, &driver) == MountResult::Done)
        {
            continue;
        }
        for (size_t begun = 0; begun < index; ++begun)
        {
            if (PointOfLocked(found.drivers[begun], point))
            {
                mounts.CancelUnmount(point);
            }
        }
        return false;
    }
    return true;
}

void CancelFrom(const DiskMounts& found, size_t first, char (&point)[Path::MaximumLength])
{
    Sync::SpinLockGuard guard(mount_lock);
    for (size_t index = first; index < found.count; ++index)
    {
        if (PointOfLocked(found.drivers[index], point))
        {
            mounts.CancelUnmount(point);
        }
    }
}

bool InUse(const DiskMounts& found, MountInUse in_use, char (&point)[Path::MaximumLength])
{
    for (size_t index = 0; index < found.count && in_use != nullptr; ++index)
    {
        bool known;
        {
            Sync::SpinLockGuard guard(mount_lock);
            known = PointOfLocked(found.drivers[index], point);
        }
        if (known && in_use(point))
        {
            return true;
        }
    }
    return false;
}

MountResult UnmountAll(const DiskMounts& found, char (&point)[Path::MaximumLength])
{
    for (size_t index = 0; index < found.count; ++index)
    {
        Driver* const driver = found.drivers[index];
        bool detached;
        {
            const Held held(driver);
            detached = driver->Detach();
        }
        {
            Sync::SpinLockGuard guard(mount_lock);
            if (detached && PointOfLocked(driver, point))
            {
                mounts.FinishUnmount(point);
            }
        }
        if (!detached)
        {
            CancelFrom(found, index, point);
            return MountResult::Failed;
        }
        Filesystem::Drivers::Unmounted(driver);
    }
    return MountResult::Done;
}

MountResult EjectLoadedDisk(Storage::Disk& disk, MountInUse in_use)
{
    DiskMounts found;
    char point[Path::MaximumLength];
    Filesystem::Drivers::SetDiskEjecting(disk, true);
    CollectDiskMounts(disk, &found);
    MountResult result = MountResult::Busy;
    if (!InUse(found, in_use, point) && BeginAll(found, point))
    {
        result = UnmountAll(found, point);
    }
    if (result == MountResult::Done)
    {
        Filesystem::Drivers::ForgetDiskVolumes(disk);
        result = disk.Flush() ? MountResult::Done : MountResult::Failed;
    }
    if (result != MountResult::Done)
    {
        Filesystem::Drivers::SetDiskEjecting(disk, false);
        return result;
    }
    char line[96];
    if (!disk.Eject())
    {
        disk.MarkEjected();
        if (String::FormatTo(line, sizeof(line), "Storage: {}: the drive refused to stop",
                             disk.Name()))
        {
            logger.Warning(line);
        }
    }
    if (String::FormatTo(line, sizeof(line), "Storage: {}: ejected, safe to unplug", disk.Name()))
    {
        logger.Info(line);
    }
    return MountResult::Done;
}

} // namespace

MountResult EjectDisk(const char* disk, MountInUse in_use)
{
    if (disk == nullptr)
    {
        return MountResult::Invalid;
    }
    Storage::Disk* const target = Storage::Acquire(StripDevicePrefix(disk));
    if (target == nullptr || target->Gone())
    {
        if (target != nullptr)
        {
            target->Release();
        }
        return MountResult::NotFound;
    }
    MountResult result = MountResult::NotSupported;
    if (target->Info().removable)
    {
        result = target->Ejected() ? MountResult::Done : EjectLoadedDisk(*target, in_use);
    }
    target->Release();
    return result;
}

MountResult Remount(const char* point, Filesystem::MountMode mode, OpenFiles open)
{
    if (point == nullptr)
    {
        return MountResult::Invalid;
    }
    Driver* driver = nullptr;
    {
        Sync::SpinLockGuard guard(mount_lock);
        driver = mounts.AcquirePoint(point);
        if (driver == nullptr)
        {
            return mounts.Find(point) != nullptr ? MountResult::Busy : MountResult::NotFound;
        }
    }
    MountResult result = MountResult::Done;
    const Held held(driver);
    const Filesystem::Properties& properties = driver->Attributes();
    const bool read_only_mode = mode == Filesystem::MountMode::ReadOnly;
    if (properties.devices)
    {
        result = MountResult::Invalid;
    }
    else if (properties.read_only)
    {
        result = read_only_mode ? MountResult::Done : MountResult::ReadOnly;
    }
    else if (read_only_mode && open.writer)
    {
        result = MountResult::Busy;
    }
    else if (!read_only_mode && open.any && driver->RemountReplays())
    {
        result = MountResult::Busy;
    }
    else if (!driver->Remount(mode))
    {
        result = driver->LastError() == User::SyscallErrorReadOnly ? MountResult::ReadOnly
                                                                   : MountResult::Failed;
    }
    Release(driver);
    return result;
}

const Filesystem::Driver* MountedAt(const char* point)
{
    if (point == nullptr)
    {
        return nullptr;
    }
    Sync::SpinLockGuard guard(mount_lock);
    return mounts.Find(point);
}

bool DescribeRoot(const char** type, const char** source, bool* read_only,
                  Storage::ReadOnlyReason* reason)
{
    if (type == nullptr || source == nullptr || read_only == nullptr)
    {
        return false;
    }
    {
        Sync::SpinLockGuard guard(mount_lock);
        const Driver* driver = mounts.Find("/");
        if (driver == nullptr || !types.Describe(driver, type, source))
        {
            return false;
        }
        *read_only = driver->IsMountedReadOnly();
    }
    if (reason != nullptr)
    {
        const Storage::Disk* const boot = Storage::BootDisk();
        *reason = *read_only && boot != nullptr ? boot->Info().read_only_reason
                                                : Storage::ReadOnlyReason::None;
    }
    return true;
}

bool DescribeMount(uint32_t index, Procfs::MountStatus* status)
{
    if (status == nullptr)
    {
        return false;
    }
    Sync::SpinLockGuard guard(mount_lock);
    const char* point = nullptr;
    Driver* driver = nullptr;
    if (!mounts.At(index, &point, &driver))
    {
        return false;
    }
    const char* source = nullptr;
    if (!types.Describe(driver, &status->type, &source))
    {
        status->type = "unknown";
        source = "none";
    }
    CopyText(status->source_text, sizeof(status->source_text), source);
    status->source = status->source_text;
    CopyText(status->point, sizeof(status->point), point);
    status->read_only = driver->IsMountedReadOnly();
    return true;
}

bool Open(const char* path, FileHandle* file)
{
    if (path == nullptr || file == nullptr)
    {
        return false;
    }
    Use use(path);
    Filesystem::Node node = {};
    uint64_t size = 0;
    if (use.driver == nullptr || *use.inner == '\0' || !use.driver->Open(use.inner, &node, &size))
    {
        return false;
    }
    *file = {use.driver, node, size, 0, true};
    use.Keep();
    return true;
}

bool Read(FileHandle* file, void* buffer, uint64_t length, uint64_t* bytes_read)
{
    if (bytes_read == nullptr)
    {
        return false;
    }
    *bytes_read = 0;
    if (file == nullptr || !file->open || file->driver == nullptr ||
        (length > 0 && buffer == nullptr) || file->offset > file->size)
    {
        return false;
    }
    const Held held(file->driver);
    if (!file->driver->Read(file->node, file->size, file->offset, buffer, length, bytes_read))
    {
        return false;
    }
    if (HasSize(*file))
    {
        file->offset += *bytes_read;
    }
    return true;
}

bool Seek(FileHandle* file, uint64_t offset)
{
    if (file == nullptr || !file->open || file->driver == nullptr ||
        (HasSize(*file) && offset > file->size))
    {
        return false;
    }
    file->offset = HasSize(*file) ? offset : 0;
    return true;
}

bool Stat(const char* path, FileInfo* info)
{
    if (path == nullptr || info == nullptr)
    {
        return false;
    }
    *info = {};
    const Use use(path);
    if (use.driver == nullptr || !use.driver->Stat(use.inner, info))
    {
        // "/" with nothing mounted there holds the other mount points, and a mount point is a
        // directory even when its driver cannot describe its root.
        if (!(use.driver == nullptr ? IsRoot(path) : path[0] == '/' && *use.inner == '\0'))
        {
            return false;
        }
        *info = {};
        info->node = RootSerialNumber;
        info->mode = User::ModeDirectory | RootDirectoryMode;
        info->link_count = 1;
    }
    if (use.driver != nullptr)
    {
        info->device = DeviceOf(use.driver);
    }
    return true;
}

bool StatOpen(const FileHandle& file, FileInfo* info)
{
    if (info == nullptr || !file.open || file.driver == nullptr)
    {
        return false;
    }
    *info = {};
    {
        const Held held(file.driver);
        if (!file.driver->StatNode(file.node, info))
        {
            return false;
        }
    }
    if (HasSize(file))
    {
        info->size = file.size;
    }
    info->device = DeviceOf(file.driver);
    return true;
}

void Close(FileHandle* file)
{
    if (file == nullptr)
    {
        return;
    }
    if (file->open && file->driver != nullptr)
    {
        {
            const Held held(file->driver);
            file->driver->Close(file->node);
        }
        Release(file->driver);
    }
    *file = {};
}

bool Create(const char* path, FileHandle* file, const Filesystem::Creation& creation)
{
    if (path == nullptr || file == nullptr)
    {
        return false;
    }
    Use use(path);
    Filesystem::Node node = {};
    uint64_t size = 0;
    if (!MayChange(use.driver, use.inner) ||
        !Changed(use.driver, use.driver->Create(use.inner, creation, &node, &size)))
    {
        return false;
    }
    *file = {use.driver, node, size, 0, true, creation.reserve};
    use.Keep();
    return true;
}

bool Write(FileHandle* file, const void* buffer, uint64_t length, uint64_t* bytes_written)
{
    if (bytes_written == nullptr)
    {
        return false;
    }
    *bytes_written = 0;
    if (file == nullptr || !file->open || file->driver == nullptr)
    {
        return Refuse(User::SyscallErrorBadDescriptor);
    }
    if (file->driver->Dead())
    {
        return Refuse(User::SyscallErrorInputOutput);
    }
    if (file->driver->IsMountedReadOnly())
    {
        return Refuse(User::SyscallErrorReadOnly);
    }
    const Held held(file->driver);
    const bool written =
        Changed(file->driver, file->driver->Write(&file->node, &file->size, file->offset, buffer,
                                                  length, bytes_written, file->reserve));
    if (HasSize(*file))
    {
        file->offset += *bytes_written;
    }
    return written;
}

bool Truncate(FileHandle* file, uint64_t size)
{
    if (file == nullptr || !file->open || file->driver == nullptr)
    {
        return Refuse(User::SyscallErrorBadDescriptor);
    }
    if (file->driver->Dead())
    {
        return Refuse(User::SyscallErrorInputOutput);
    }
    if (file->driver->IsMountedReadOnly())
    {
        return Refuse(User::SyscallErrorReadOnly);
    }
    const Held held(file->driver);
    const bool truncated =
        Changed(file->driver, file->driver->Truncate(&file->node, &file->size, size));
    if (file->offset > file->size)
    {
        file->offset = file->size;
    }
    return truncated;
}

bool ReadDirectory(const char* path, uint32_t index, Filesystem::DirectoryEntry* entry)
{
    if (path == nullptr || entry == nullptr)
    {
        return false;
    }
    Driver* child = nullptr;
    bool mount_point = false;
    uint32_t mounted_children = 0;
    {
        Sync::SpinLockGuard guard(mount_lock);
        mount_point = mounts.AcquireChild(path, index, entry, &child);
        if (!mount_point)
        {
            mounted_children = mounts.ChildCount(path);
            index -= mounted_children;
        }
    }
    if (!mount_point)
    {
        const Use use(path);
        if (use.driver == nullptr)
        {
            return false;
        }
        if (mounted_children == 0)
        {
            return use.driver->ReadDirectory(use.inner, index, entry);
        }
        // A mount hides the parent's own entry of that name, so the parent's index counts the
        // entries left after those are skipped.
        for (uint32_t position = 0; use.driver->ReadDirectory(use.inner, position, entry);
             ++position)
        {
            bool hidden = false;
            {
                Sync::SpinLockGuard guard(mount_lock);
                hidden = mounts.HasChildNamed(path, entry->name);
            }
            if (!hidden && index-- == 0)
            {
                return true;
            }
        }
        return false;
    }
    // A mount point's node is its filesystem's root, as stat reports it.
    if (child != nullptr)
    {
        FileInfo root = {};
        {
            const Held held(child);
            if (child->Stat("", &root))
            {
                entry->node = root.node;
            }
        }
        Release(child);
    }
    return true;
}

bool IsEmptyDirectory(const char* path)
{
    if (path == nullptr)
    {
        return false;
    }
    {
        Sync::SpinLockGuard guard(mount_lock);
        if (mounts.ChildCount(path) > 0)
        {
            return false;
        }
    }
    const Use use(path);
    Filesystem::DirectoryEntry entry = {};
    return use.driver != nullptr && !use.driver->ReadDirectory(use.inner, 0, &entry);
}

bool IsDirectory(const char* path)
{
    if (path == nullptr)
    {
        return false;
    }
    const Use use(path);
    if (use.driver == nullptr)
    {
        return IsRoot(path);
    }
    return (path[0] == '/' && *use.inner == '\0') || use.driver->IsDirectory(use.inner);
}

bool IsReadOnly(const char* path)
{
    if (path == nullptr)
    {
        return false;
    }
    const Use use(path);
    return use.driver != nullptr &&
           (use.driver->IsMountedReadOnly() || use.driver->IsReadOnly(use.inner));
}

bool IsDead(const char* path)
{
    if (path == nullptr)
    {
        return false;
    }
    const Use use(path);
    return use.driver != nullptr && use.driver->Dead();
}

bool IsMountPoint(const char* path)
{
    if (path == nullptr || path[0] != '/')
    {
        return false;
    }
    const char* inner;
    return Locate(path, &inner) == nullptr ? IsRoot(path) : *inner == '\0';
}

bool HasMountInside(const char* path)
{
    Sync::SpinLockGuard guard(mount_lock);
    return mounts.HasInside(path);
}

bool IsTracked(const FileHandle& file)
{
    return file.open && file.driver != nullptr && file.driver->Attributes().tracked;
}

FileKey KeyOf(const FileHandle& file)
{
    return {file.driver, file.node.id};
}

bool IsWritable(const FileHandle& file)
{
    return file.driver != nullptr && !file.driver->IsMountedReadOnly();
}

bool IsDevice(const FileHandle& file)
{
    return file.driver != nullptr && file.driver->Attributes().devices;
}

bool DeviceNode(const FileHandle& file, uint32_t* node)
{
    if (node == nullptr || !IsDevice(file))
    {
        return false;
    }
    *node = static_cast<uint32_t>(file.node.id);
    return true;
}

bool MakeDirectory(const char* path, const Filesystem::Creation& creation)
{
    if (path == nullptr)
    {
        return false;
    }
    const Use use(path);
    return MayChange(use.driver, use.inner) &&
           Changed(use.driver, use.driver->MakeDirectory(use.inner, creation));
}

bool RemoveDirectory(const char* path)
{
    if (path == nullptr)
    {
        return false;
    }
    const Use use(path);
    return MayChange(use.driver, use.inner) &&
           Changed(use.driver, use.driver->RemoveDirectory(use.inner));
}

bool Remove(const char* path)
{
    if (path == nullptr)
    {
        return false;
    }
    const Use use(path);
    return MayChange(use.driver, use.inner) && Changed(use.driver, use.driver->Remove(use.inner));
}

bool SameFilesystem(const char* left, const char* right)
{
    if (left == nullptr || right == nullptr)
    {
        return false;
    }
    const char* inner;
    return Locate(left, &inner) == Locate(right, &inner);
}

bool Rename(const char* from, const char* to, bool reserve)
{
    if (from == nullptr || to == nullptr)
    {
        return false;
    }
    const char* from_inner;
    const char* to_inner;
    Driver* const from_driver = Locate(from, &from_inner);
    if (from_driver != nullptr && Locate(to, &to_inner) != from_driver)
    {
        return MayChange(from_driver, from_inner) && Refuse(User::SyscallErrorCrossDevice);
    }
    const Use use(from);
    if (!MayChange(use.driver, use.inner))
    {
        return false;
    }
    if (HasMountInside(from))
    {
        return Refuse(User::SyscallErrorBusy);
    }
    if (Locate(to, &to_inner) != use.driver)
    {
        return Refuse(User::SyscallErrorCrossDevice);
    }
    return MayChange(use.driver, to_inner) &&
           Changed(use.driver, use.driver->Rename(use.inner, to_inner, reserve));
}

uint32_t FirstLink(char* path, uint32_t from)
{
    if (path == nullptr || path[0] != '/')
    {
        return 0;
    }
    uint32_t end = 0;
    while (path[end] != '\0')
    {
        ++end;
    }
    // Walks back one mount at a time, from the deepest; the earliest link found wins.
    uint32_t found = 0;
    while (end > from)
    {
        const char saved = path[end];
        path[end] = '\0';
        uint32_t point_length = 0;
        {
            const Use use(path);
            if (use.driver != nullptr)
            {
                const auto inner = static_cast<uint32_t>(use.inner - path);
                point_length = *use.inner == '\0' ? end : (inner > 1 ? inner - 1 : 1);
                uint32_t link_end = 0;
                if (*use.inner != '\0' && use.driver->FindLink(use.inner, &link_end))
                {
                    found = inner + link_end;
                }
            }
        }
        path[end] = saved;
        if (point_length <= 1)
        {
            break;
        }
        // The components before the mount point belong to the mounts that hold its parent.
        uint32_t parent = point_length;
        while (parent > 0 && path[parent - 1] != '/')
        {
            --parent;
        }
        end = parent > 1 ? parent - 1 : 1;
    }
    return found;
}

bool ReadLink(const char* path, char* buffer, uint32_t capacity, uint32_t* length)
{
    if (path == nullptr || buffer == nullptr || length == nullptr)
    {
        return false;
    }
    const Use use(path);
    return use.driver != nullptr && *use.inner != '\0' &&
           use.driver->ReadLink(use.inner, buffer, capacity, length);
}

bool SymbolicLink(const char* path, const char* target, const Filesystem::Creation& creation)
{
    if (path == nullptr || target == nullptr)
    {
        return false;
    }
    const Use use(path);
    return MayChange(use.driver, use.inner) &&
           Changed(use.driver, use.driver->SymbolicLink(use.inner, target, creation));
}

bool Link(const char* from, const char* to, bool reserve)
{
    if (from == nullptr || to == nullptr)
    {
        return false;
    }
    const char* from_inner;
    const char* to_inner;
    Driver* const from_driver = Locate(from, &from_inner);
    if (from_driver != nullptr && Locate(to, &to_inner) != from_driver)
    {
        return MayChange(from_driver, from_inner) && Refuse(User::SyscallErrorCrossDevice);
    }
    const Use use(from);
    if (!MayChange(use.driver, use.inner))
    {
        return false;
    }
    if (Locate(to, &to_inner) != use.driver)
    {
        return Refuse(User::SyscallErrorCrossDevice);
    }
    return MayChange(use.driver, to_inner) &&
           Changed(use.driver, use.driver->Link(use.inner, to_inner, reserve));
}

bool ClearSetIdBits(FileHandle* file)
{
    if (file == nullptr || !file->open || file->driver == nullptr)
    {
        return Refuse(User::SyscallErrorBadDescriptor);
    }
    if (file->driver->Dead())
    {
        return Refuse(User::SyscallErrorInputOutput);
    }
    if (file->driver->IsMountedReadOnly())
    {
        return Refuse(User::SyscallErrorReadOnly);
    }
    const Held held(file->driver);
    return Changed(file->driver, file->driver->ClearSetIdBits(file->node));
}

bool StoresAttributes(const char* path)
{
    if (path == nullptr)
    {
        return false;
    }
    const Use use(path);
    return use.driver != nullptr && use.driver->StoresAttributes();
}

bool SetAttributes(const char* path, const Filesystem::AttributeChange& change)
{
    if (path == nullptr)
    {
        return false;
    }
    const Use use(path);
    // A mount's root takes attributes too, unlike a rename or a removal.
    if (use.driver == nullptr)
    {
        return Refuse(User::SyscallErrorNotFound);
    }
    if (use.driver->Dead())
    {
        return Refuse(User::SyscallErrorInputOutput);
    }
    if (use.driver->IsMountedReadOnly())
    {
        return Refuse(User::SyscallErrorReadOnly);
    }
    return Changed(use.driver, use.driver->SetAttributes(use.inner, change));
}

uint64_t LastError()
{
    return Scheduler::CurrentLocal().filesystem_error;
}

namespace
{

// Quiesce's lock: not released, and not taken twice by the task that holds it already.
void KeepLocked(Sync::VolumeMutex& lock) NO_THREAD_SAFETY_ANALYSIS
{
    if (!lock.HeldByCurrentTask())
    {
        lock.LockWithOthers();
    }
}

// One mount at a time under its volume lock; a task keeping them takes each one beside the
// others it holds, and keeps the mount's user too.
template <typename Call> bool ForEachMount(Call call, bool keep_locked = false)
{
    bool done = true;
    for (uint32_t index = 0; index < MountTable::Capacity; ++index)
    {
        Driver* driver = nullptr;
        {
            Sync::SpinLockGuard guard(mount_lock);
            const char* point = nullptr;
            if (!mounts.At(index, &point, &driver))
            {
                break;
            }
            driver = mounts.AcquirePoint(point);
        }
        if (driver == nullptr)
        {
            continue;
        }
        if (keep_locked)
        {
            KeepLocked(driver->VolumeLock());
            done = call(*driver) && done;
            continue;
        }
        {
            const Held held(driver);
            done = call(*driver) && done;
        }
        Release(driver);
    }
    return done;
}

} // namespace

bool SyncAll()
{
    return ForEachMount(
        [](Driver& driver)
        {
            const bool synced = driver.Sync();
            driver.RefreshMode();
            return synced;
        });
}

bool SyncPeriodic()
{
    return ForEachMount(
        [](Driver& driver)
        {
            const bool synced = !driver.SyncsInBackground() || driver.Sync();
            driver.RefreshMode();
            return synced;
        });
}

bool DetachAll(bool keep_locked)
{
    return ForEachMount(
        [](Driver& driver)
        {
            const bool detached = driver.Detach();
            driver.RefreshMode();
            return detached;
        },
        keep_locked);
}

bool SupportsLinks(const char* path, Filesystem::LinkKind kind)
{
    if (path == nullptr)
    {
        return false;
    }
    const Use use(path);
    return use.driver != nullptr && use.driver->SupportsLinks(kind);
}

} // namespace FeatherOS::VFS
