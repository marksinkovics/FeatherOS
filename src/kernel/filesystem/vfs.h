#ifndef FEATHEROS_FILESYSTEM_VFS_H
#define FEATHEROS_FILESYSTEM_VFS_H

#include "kernel/filesystem/filesystem.h"
#include "kernel/filesystem/mount_table.h"
#include "kernel/storage/disk_driver.h"

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::Procfs
{
struct MountStatus;
struct VolumeStatus;
} // namespace FeatherOS::Procfs

namespace FeatherOS::Filesystem
{
class CoreDriver;
} // namespace FeatherOS::Filesystem

// One tree over the mounted filesystems. At boot, with their type and source: the initramfs's
// "system" directory at "/system" (initramfs, initramfs), the RAM filesystem's two roots at "/etc"
// (tmpfs, etc) and "/tmp" (tmpfs, tmp), devices at "/dev" (devfs, devfs), generated process files
// at "/proc" (procfs, procfs), and one of the virtio block device's FAT16, ext2, ext3 or ext4
// volumes at "/" (its type and its partition's name, such as ext2 and vda1). The disk's other
// volumes are registered the same way, such as fat16 and vda2, but not mounted. A path belongs to
// the mount with the longest mount point that is a whole-component prefix of it, so a mount hides
// whatever its parent filesystem has at that path. Each of these instances keeps its contents while
// unmounted and can be mounted at one point at a time.
//
// The calls below take physical paths, without symbolic links, ".", ".." or repeated '/', and no
// driver follows a link: a call on a link acts on the link itself. ResolvePath turns any absolute
// path into its physical one first, following links across mounts.
//
// Each call holds the volume lock (Driver::VolumeLock) of the driver it uses, unless the calling
// task holds it already, as Files does around a sequence of calls; a task holds one volume lock at
// a time, so a sequence must stay on one volume.
namespace FeatherOS::VFS
{

using FileInfo = Filesystem::FileInfo;

enum class Follow : uint8_t
{
    // A link in the last component too, as open, stat, exec and chdir do.
    All,
    // Not one in the last component, as lstat, readlink, unlink, rename, symlink and link do.
    NotLast,
};

enum class WalkResult : uint8_t
{
    Done,
    // A missing directory before "..", or a link that cannot be read or is empty.
    NotFound,
    // ".." after something that is not a directory.
    NotDirectory,
    // More than User::MaximumSymbolicLinks links on the way.
    Loop,
    // A component over User::MaximumNameLength, or a path that grew past Path::MaximumLength.
    NameTooLong,
    // The gate refused a directory the walk left (SyscallErrorAccessDenied).
    Refused,
};

// What ResolvePath asks where it leaves a directory behind. The caller of the walk implements it,
// so the answer can depend on who walks.
class WalkGate
{
public:
    WalkGate() = default;
    WalkGate(const WalkGate&) = delete;
    WalkGate& operator=(const WalkGate&) = delete;

    // ".." from directory, a physical path: Done only if it is a directory the walk may leave.
    virtual WalkResult Leaving(const char* directory) = 0;
    // The target of the link at a physical path, as ReadLink below; NotFound if it cannot be read.
    // It is asked before any other test of that link, and a refusal is final.
    virtual WalkResult ReadLink(const char* link, char* target, uint32_t capacity,
                                uint32_t* length) = 0;

protected:
    ~WalkGate() = default;
};

// One walk's buffers, for keeping them off the kernel stack: the result in path, and the rest of
// the path still to walk and the last link's target as work space.
struct PathWalk
{
    char path[Path::MaximumLength];
    char pending[Path::MaximumLength];
    char target[Path::MaximumLength];
};

struct FileHandle
{
    Filesystem::Driver* driver;
    Filesystem::Node node;
    uint64_t size;
    uint64_t offset;
    bool open;
    // Writes through this handle may take the blocks a volume keeps for uid 0: the opener's
    // right, which stays with the open file.
    bool reserve = true;
};

// Names one file across all its handles.
struct FileKey
{
    const Filesystem::Driver* filesystem;
    uint64_t node;

    bool operator==(const FileKey&) const = default;
};

// The filesystems that need no disk, in the order "/" lists them: /system, /etc, /dev, /proc and
// /tmp. Those already mounted somewhere are left alone.
bool MountBuiltIn();
// The index of the root among volumes whose partition numbers are given, 0 for none: the one with
// number requested if that is not 0, else the lowest number; NoRoot if there is none.
constexpr size_t NoRoot = SIZE_MAX;
size_t ChooseRoot(const size_t* partitions, size_t count, size_t requested);
// Mounts a partition with a FAT16, ext2, ext3 or ext4 volume at "/", replacing an earlier root,
// and registers each such volume under its type and partition name. The root is partition number
// requested if that is not 0 and the volume mounts, else the lowest-numbered one; *honored says
// whether requested was used (true for 0). A volume mounted elsewhere is kept; one that refuses
// writes becomes a read-only root; a journal needing recovery is replayed.
bool MountBlockDevice(size_t requested = 0, bool* honored = nullptr);
// For a machine with no disk: the RAM filesystem's third root (tmpfs, root) at "/", replacing any
// earlier root, with an empty "/home". It shares the 128 entries and 4 MiB of /tmp and /etc, and
// MountBlockDevice replaces it. /etc stays the initramfs's RAM copy.
bool MountRamRoot();
// Copies the initramfs's "etc" files into /etc, so they can be changed until the next boot.
bool LoadEtc();
// Never overwrites a file the root's /etc has. Callable again after the root is mounted anew.
// False, with /etc as it was, for a read-only root or when the copy failed.
bool UseRootEtc();
// Above this an account file counts as unreadable (64 lines of 256 bytes are 16 KiB).
constexpr uint64_t MaximumAccountFileSize = 32 * 1024;
enum class RootAccounts : uint8_t
{
    // None of the four files is on the root, or the root is the RAM one.
    None,
    Copied,
    // One of them could not be read: shadow is empty, so nobody logs in, and security-version
    // says set up, so init makes no default accounts (docs/design/security.md 5.12).
    Unreadable,
    // Even that could not be written (the RAM /etc is full): the caller must not go on, since
    // init would make the default accounts, which have no password.
    Failed,
};
// For a disk root whose /etc is the RAM copy, read-only or not filled: puts the root's passwd,
// group, shadow and security-version in the RAM /etc, as uid 0 (shadow 0600), and nothing of the
// initramfs's under those names. Before init, on the boot CPU alone; changes no disk.
RootAccounts LoadRootAccounts();
// Registers a disk volume under its type and source name for Mount, or drops the registration if
// it holds no filesystem or has no name.
void RegisterVolume(Filesystem::CoreDriver& driver);
// Any driver under a type and source for Mount, which keep the pointers: the host tests' fake. A
// driver registered again moves to the new names; false if they are taken or empty.
bool RegisterVolume(Filesystem::Driver& driver, const char* type, const char* source);
// Drops the volume's registration unless it is mounted; false, unchanged, if it is.
bool UnregisterVolumeIfUnmounted(const Filesystem::Driver* driver);
// point is an absolute path without ".", "..", repeated or trailing '/'. UnknownType for a type
// nothing registered, NotFound for a source the type does not have, NoDevice for a volume whose
// disk is gone, Busy if the point is taken or the instance is mounted elsewhere, Failed if the
// driver could not reopen its volume. A source may start with "/dev/". A driver
// that is read-only or whose volume refuses writes mounts read-only whatever mode asks; callers
// mount one at a time. Invalid: setuid on anything but an ext volume or together with owned, or
// owned on a driver that cannot squash.
MountResult Mount(const char* type, const char* source, const char* point,
                  Filesystem::MountMode mode = Filesystem::MountMode::ReadWrite,
                  const MountFlags& flags = {});
// Busy while one of its files is open, an operation on it is in progress or another mount point
// lies inside it; otherwise detaches the driver (a journalled volume is closed, so the medium is
// clean) and removes the mount, which Failed leaves in place.
MountResult Unmount(const char* point);
// True if something, such as a process's working directory, keeps the mount at point in use.
using MountInUse = bool (*)(const char* point);
// Unmounts every mount of the removable disk called disk ("sda", or "/dev/sda") or none, then
// flushes the drive, stops it and marks it ejected; Done at once for an ejected disk. NotFound: no
// such disk, or it is gone. NotSupported: not removable. Busy: a mount of the disk is in use
// (in_use, which runs with no lock held), has a mount inside it or is being unmounted; nothing is
// unmounted. Failed: a sync or the flush failed; the mounts already unmounted stay so and the
// rest stay mounted. Callers hold the namespace lock and no volume lock.
MountResult EjectDisk(const char* disk, MountInUse in_use = nullptr);
// Which files are open on one mount, as Files counts them.
struct OpenFiles
{
    bool any;
    bool writer;
};
// The driver of the mount holding path (a bare name is a file in /system), for comparing and for
// its volume lock; the driver must not be called without it.
Filesystem::Driver* Locate(const char* path, const char** inner);
// The same driver, counted as a user of its mount until ReleaseMount, so the mount cannot be
// removed meanwhile; null if there is none or it is being unmounted.
Filesystem::Driver* AcquireMount(const char* path);
// The same, and where path continues inside the mount, as Locate gives it.
Filesystem::Driver* AcquireMount(const char* path, const char** inner);
void ReleaseMount(const Filesystem::Driver* driver);
// Changes the mode of the mount at point only, not of those inside it. NotFound: no mount there.
// Invalid: /dev. ReadOnly: read-write asked of /system, /proc or a medium that refuses writes (a
// refusal after mounting is final until the next mount); read-only asked of those gives Done.
// Busy: the mount is being unmounted, a writer is open (to read-only), or any file is open when
// the remount would replay a journal. Failed: the medium could not be made read-only; the mount
// stays, read-only if it now refuses writes. With flags, the mount's no_execute and setuid become
// as given when the remount is Done (a remount that asks for neither clears them); Invalid for
// owned, and for setuid on a mount that cannot honour it. Without, they stay.
MountResult Remount(const char* point, Filesystem::MountMode mode, OpenFiles open = {},
                    const MountFlags* flags = nullptr);
// The driver mounted exactly at point, for comparing only; null if none.
const Filesystem::Driver* MountedAt(const char* point);
// Syncs every mounted driver, one at a time under its volume lock; false if one failed. Callers
// hold no volume lock.
bool SyncAll();
// Syncs every mounted driver that wants it in the background; false if one failed. Callers hold
// no volume lock.
bool SyncPeriodic();
// Detaches every mounted driver without removing it, as shutting down does; false if one failed.
// With keep_locked the calling task takes every driver's volume lock and its mount user for good
// (Files::Quiesce), beside any it holds.
bool DetachAll(bool keep_locked = false);
// The type and source of the filesystem at "/", as /proc/mounts names them, and whether it is
// mounted read-only; false with nothing there. A read-only root also gets, in *reason when it is
// not null, the boot disk's reason for refusing writes (None when the disk itself writes).
bool DescribeRoot(const char** type, const char** source, bool* read_only,
                  Storage::ReadOnlyReason* reason = nullptr);
// The index-th mount, in mount order, for /proc/mounts; false past the last one.
bool DescribeMount(uint32_t index, Procfs::MountStatus* status);
// The index-th mount's space counts for /proc/fsstat, all zero for a driver with none. Takes the
// volume's lock, so the caller holds no volume lock.
bool DescribeVolume(uint32_t index, Procfs::VolumeStatus* status);

// A handle keeps its mount busy until Close.
bool Open(const char* path, FileHandle* file);
bool Read(FileHandle* file, void* buffer, uint64_t length, uint64_t* bytes_read);
// Devices accept any offset; other files at most their size.
bool Seek(FileHandle* file, uint64_t offset);
// Any file, directory or link, without following links. info->device is the mount's number.
bool Stat(const char* path, FileInfo* info);
// What Stat reports for an open file, with the handle's size.
bool StatOpen(const FileHandle& file, FileInfo* info);
void Close(FileHandle* file);
// Disk, /tmp and /etc files can be created and changed, and devices take writes. A handle caches
// the file's size, so other handles to the same file do not see its changes.
bool Create(const char* path, FileHandle* file,
            const Filesystem::Creation& creation = Filesystem::KernelFile);
// Writes at the handle's offset and advances it; *bytes_written may be short if space runs out.
bool Write(FileHandle* file, const void* buffer, uint64_t length, uint64_t* bytes_written);
bool Truncate(FileHandle* file, uint64_t size);
bool Remove(const char* path);
bool MakeDirectory(const char* path,
                   const Filesystem::Creation& creation = Filesystem::KernelDirectory);
bool IsDirectory(const char* path);
// True where nothing can be created or changed: /system and /proc, the bare names kernel code
// uses for the initramfs, /dev apart from its devices, and read-only mounts.
bool IsReadOnly(const char* path);
// Whether the mount holding path refuses to run programs, or honours setuid bits. Set by mount
// point; false if none is there.
bool IsNoExecute(const char* path);
bool SetNoExecute(const char* point, bool no_execute);
bool IsSetuid(const char* path);
// Whether set-ID bits count for an open file: its volume carries them (the initramfs), or it is an
// ext mount with the setuid flag that is not squashed. Read under the file's volume lock, which
// Remount holds while it changes the flag.
bool HonoursSetId(const FileHandle& file);
// The volume at path lost its medium (an unplugged USB drive): its calls fail with EIO, which
// a failed Open or Stat does not say.
bool IsDead(const char* path);
// "/" and the mount points, which can never be removed.
bool IsMountPoint(const char* path);
// Whether a mount point lies inside the directory at path, which then cannot be renamed: the mount
// table matches path text and has no way to move a mount along.
bool HasMountInside(const char* path);
// Disk, /tmp and /etc files are tracked while open, so they are not removed or written twice at
// once.
bool IsTracked(const FileHandle& file);
FileKey KeyOf(const FileHandle& file);
bool IsWritable(const FileHandle& file);
bool IsDevice(const FileHandle& file);
// The node Devices::Find gave for a device; false for anything else.
bool DeviceNode(const FileHandle& file, uint32_t* node);
bool RemoveDirectory(const char* path);
bool SameFilesystem(const char* left, const char* right);
// Within one filesystem. An existing to of the same kind (a directory only if empty) is replaced
// by the one driver call; the caller has made the kind and open-file checks.
bool Rename(const char* from, const char* to, bool reserve = true);
// Lists a directory, such as "/", "/home/docs", or "/system": first the mount points directly
// inside it, then its own entries. False past the last entry. A mount point's entry takes the lock
// of its mount, the others the directory's, never both.
bool ReadDirectory(const char* path, uint32_t index, Filesystem::DirectoryEntry* entry);
// For a caller that holds the directory's volume lock: the same, but a mount point's entry is not
// stated. *child is then that mount's driver, counted as a user of its mount, which the caller
// stats for the node number once its own hold ends and gives back with ReleaseMount; null for any
// other entry.
bool ReadDirectoryHeld(const char* path, uint32_t index, Filesystem::DirectoryEntry* entry,
                       Filesystem::Driver** child);
// The same listing in batches. *cursor is 0 at the start and opaque afterwards; any value is
// safe. Returns 0 or a syscall error, with *count at most capacity; no entry and no error is the
// end. An error that follows some entries is left for the next call. Takes no other volume's lock,
// so the caller may hold the directory's: children is capacity nulls, and a mount point's entry
// stores its mount there, acquired, for the caller to state and release.
uint64_t ReadDirectoryEntriesHeld(const char* path, uint64_t* cursor,
                                  Filesystem::DirectoryEntry* entries, uint32_t capacity,
                                  uint32_t* count, Filesystem::Driver** children);
// No mount point inside the directory and no entry of its own; what ReadDirectory says of index 0,
// without taking another volume's lock.
bool IsEmptyDirectory(const char* path);

// Puts the physical path that names what path names in walk->path. path is absolute, or a bare
// name kernel code uses for a file in /system, which is taken as it is. Every symbolic link on the
// way is replaced by its target, ".." leads to the parent of what the path named so far (after a
// link, the target's parent), and the last component is followed as follow says. A missing
// component is left for the call that follows to report, except before "..". gate is asked at each
// ".." and at each link, which it reads.
WalkResult ResolvePath(const char* path, Follow follow, PathWalk* walk, WalkGate& gate);
// For ResolvePath: the end of the first component of path that is a symbolic link, looking only
// past its first `from` characters, or 0 if there is none. Each mount's part of the path is asked
// of its own driver, and a mount point is never a link. path is physical; its characters are
// changed during the call and put back.
uint32_t FirstLink(char* path, uint32_t from);
// The target of the link at path; as Filesystem::Driver::ReadLink.
bool ReadLink(const char* path, char* buffer, uint32_t capacity, uint32_t* length);
bool SymbolicLink(const char* path, const char* target,
                  const Filesystem::Creation& creation = Filesystem::KernelFile);
// Both on one filesystem.
bool Link(const char* from, const char* to, bool reserve = true);
// The set-ID bits of the open file are off on the medium when it returns true; see
// Driver::ClearSetIdBits. The caller holds the file's volume lock and has counted the file in use.
bool ClearSetIdBits(FileHandle* file);
// Whether the filesystem at path stores owners and modes; false for a path that does not exist.
bool StoresAttributes(const char* path);
// Whether the filesystem at path is squashed (Driver::IsSquashed); false for a path that does not
// exist.
bool IsSquashed(const char* path);
// Changes what change sets of the file, directory or link at path, which is not followed.
bool SetAttributes(const char* path, const Filesystem::AttributeChange& change);
// The same for an open file, which names its node, so no path is walked again.
bool SetAttributes(FileHandle* file, const Filesystem::AttributeChange& change);
bool SupportsLinks(const char* path, Filesystem::LinkKind kind);
// Why the last Create, Write, Truncate, Remove, MakeDirectory, RemoveDirectory, Rename,
// SymbolicLink or Link that failed did, as a User::SyscallError code: SyscallErrorReadOnly on a
// read-only mount, otherwise what the driver says (SyscallErrorFailed when it cannot say). The
// calling task's own, kept in Scheduler::CurrentLocal().
uint64_t LastError();

} // namespace FeatherOS::VFS

#endif
