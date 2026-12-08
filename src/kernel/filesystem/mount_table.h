#ifndef FEATHEROS_FILESYSTEM_MOUNT_TABLE_H
#define FEATHEROS_FILESYSTEM_MOUNT_TABLE_H

#include "kernel/filesystem/filesystem.h"
#include "kernel/filesystem/path.h"

#include <stdint.h>

namespace FeatherOS::VFS
{

enum class MountResult : uint8_t
{
    Done,
    // Not a mount point, or for a mount an unknown source.
    NotFound,
    // Open files, operations in progress or mount points inside it; or, for a mount, the point
    // is taken or the instance is mounted elsewhere.
    Busy,
    Invalid,
    UnknownType,
    Full,
    // The driver could not sync, so the mount stays.
    Failed,
    // A remount to read-write of what refuses writes.
    ReadOnly,
    // A volume whose disk is gone, ejected or being ejected.
    NoDevice,
    // Ejecting a disk that cannot be ejected.
    NotSupported,
};

// What a mount asks for besides its mode (docs/design/security.md D9). Programs do not run from a
// mount with no_execute; setuid bits count on one with setuid; owned makes every node belong to
// owner. A mount starts with none of them.
struct MountFlags
{
    bool no_execute = false;
    bool setuid = false;
    bool owned = false;
    uint32_t owner = 0;
};

// Mount points are absolute paths without "." or "..", repeated '/' or a trailing '/', such as
// "/" or "/tmp". A driver instance is mounted at one point at most. The table needs no
// allocation, and its caller provides the locking.
//
// A driver is used only between Acquire and Release, and BeginUnmount succeeds only while its
// mount has no such users and then marks it, so Acquire fails for it from then on. The caller can
// therefore drop its lock to sync the driver and still be sure that nothing starts using it before
// FinishUnmount.
class MountTable
{
public:
    static constexpr uint32_t Capacity = 16;

    static bool IsValidPoint(const char* point);

    // Fails if the point is malformed or taken, the driver is mounted, or the table is full.
    bool Add(const char* point, Filesystem::Driver* driver, const MountFlags& flags = {});
    // Removes the mount whatever its users, for replacing the root at startup.
    bool Remove(const char* point);
    Filesystem::Driver* Find(const char* point) const;
    bool Holds(const Filesystem::Driver* driver) const;
    uint32_t Count() const;
    // The index-th mount in mount order; false past the last one.
    bool At(uint32_t index, const char** point, Filesystem::Driver** driver) const;
    // The mount holding an absolute path: the longest mount point that is the path or is followed
    // in it by '/'. *inner receives the rest of the path without its leading '/'s ("" for the
    // mount point itself). Null if no mount point matches.
    Filesystem::Driver* Resolve(const char* path, const char** inner) const;
    // Resolve, counting a user of the mount until Release; null while it is being unmounted.
    Filesystem::Driver* Acquire(const char* path, const char** inner);
    // The driver mounted exactly at point, counted as Acquire does.
    Filesystem::Driver* AcquirePoint(const char* point);
    void Release(const Filesystem::Driver* driver);
    // Busy while the mount has users or another mount point lies inside it; on Done the mount is
    // marked and *driver receives its driver.
    MountResult BeginUnmount(const char* point, Filesystem::Driver** driver);
    void FinishUnmount(const char* point);
    void CancelUnmount(const char* point);
    // The index-th mount point directly inside directory, in mount order, as a directory entry;
    // false past the last one. *driver receives its driver, counted as Acquire does, or null
    // while it is being unmounted.
    bool AcquireChild(const char* directory, uint32_t index, Filesystem::DirectoryEntry* entry,
                      Filesystem::Driver** driver);
    // AcquireChild for the first child mount whose device is at least minimum_device, which
    // *device receives: a walk by device keeps its place when another mount goes.
    bool AcquireChildFrom(const char* directory, uint64_t minimum_device,
                          Filesystem::DirectoryEntry* entry, Filesystem::Driver** driver,
                          uint64_t* device);
    uint32_t ChildCount(const char* directory) const;
    // Whether a mount point directly inside directory is called name.
    bool HasChildNamed(const char* directory, const char* name) const;
    // Whether any mount point lies inside path, not at it.
    bool HasInside(const char* path) const;
    // The number each mount gets when it is added, unique until the table is destroyed, for
    // st_dev; 0 for a driver that is not mounted.
    uint64_t DeviceOf(const Filesystem::Driver* driver) const;
    // Programs do not run from the mount at point (docs/design/security.md 5.3). False if no
    // mount is there.
    bool SetNoExecute(const char* point, bool no_execute);
    // False if no mount is there.
    bool SetSetuid(const char* point, bool setuid);
    // Whether the mount holding an absolute path has the flag.
    bool NoExecute(const char* path) const;
    bool Setuid(const char* path) const;
    // The same for the mount of a driver; false if it is not mounted.
    bool SetuidOf(const Filesystem::Driver* driver) const;
    // The flags of the index-th mount, in mount order.
    MountFlags FlagsAt(uint32_t index) const;

private:
    struct Entry
    {
        char point[Path::MaximumLength];
        Filesystem::Driver* driver;
        uint64_t device;
        uint32_t users;
        bool unmounting;
        MountFlags flags;
    };

    void AcquireEntry(Entry& mount, const char* name, Filesystem::DirectoryEntry* entry,
                      Filesystem::Driver** driver);
    int32_t IndexOf(const char* point) const;
    int32_t ResolveIndex(const char* path, const char** inner) const;

    Entry entries[Capacity] = {};
    uint32_t count = 0;
    uint64_t next_device = 1;
};

} // namespace FeatherOS::VFS

#endif
