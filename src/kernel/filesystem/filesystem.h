#ifndef FEATHEROS_FILESYSTEM_FILESYSTEM_H
#define FEATHEROS_FILESYSTEM_FILESYSTEM_H

#include "kernel/accounts.h"
#include "kernel/security/access.h"
#include "kernel/sync/mutex.h"
#include "user/syscall_abi.h"

#include <atomic>
#include <optional>
#include <stdint.h>

// The interface between the VFS and a mounted filesystem. Paths reaching a driver are relative to
// its mount point, such as "docs/a.txt", with "" for its root.
namespace FeatherOS::Filesystem
{

struct DirectoryEntry
{
    // A FAT long name if the entry has one, otherwise "NAME.EXT", and a terminator.
    char name[User::MaximumNameLength + 1];
    // The mode's type bits (User::ModeDirectory and the rest); 0 if unknown.
    uint32_t type;
    // As FileInfo::node; 0 if unknown.
    uint64_t node;
    // 0 for directories.
    uint64_t size;
};

// Since 1970-01-01 UTC.
struct Timestamp
{
    int64_t seconds;
    uint32_t nanoseconds;
};

struct FileInfo
{
    // Unique within the filesystem while the file exists.
    uint64_t node;
    uint64_t size;
    // Type and permission bits, as st_mode holds them.
    uint32_t mode;
    uint32_t link_count;
    uint32_t owner;
    uint32_t group;
    Timestamp access_time;
    Timestamp modify_time;
    Timestamp change_time;
    // The mount's number, which the VFS fills in; drivers leave it.
    uint64_t device;
};

// An open file as its driver identifies it; the VFS never looks inside. The ID stays the same for
// every handle to the same file while it exists, so it keys the open-file rules.
struct Node
{
    uint64_t id;
    uint64_t payload;
};

enum class LinkKind : uint8_t
{
    Symbolic,
    Hard,
};

// What a new file, directory or link starts with. mode is the permission bits, already cut by the
// file mask and unused by a link; reserve says whether the call may take the blocks a volume keeps
// for uid 0. A driver without owners ignores all of it. payer is who a RAM filesystem charges the
// new node to.
struct Creation
{
    uint32_t mode;
    uint32_t owner;
    uint32_t group;
    bool reserve;
    Accounts::Payer payer = {};
};

inline constexpr Creation KernelFile{0644, 0, 0, true};
inline constexpr Creation KernelDirectory{0755, 0, 0, true};

// Only the fields that are set change.
struct AttributeChange
{
    std::optional<uint32_t> mode;
    std::optional<uint32_t> owner;
    std::optional<uint32_t> group;
    std::optional<Timestamp> access_time;
    std::optional<Timestamp> modify_time;
    // Only for a driver that stores no clock of its own; the shared core stamps it itself.
    std::optional<Timestamp> change_time;
};

enum class MountMode : uint8_t
{
    ReadWrite,
    // Nothing on the mount changes, whatever the driver could write.
    ReadOnly,
};

struct Properties
{
    // Nothing on it can be created, written or removed.
    bool read_only;
    // Its open files are tracked, so a file is not removed or written by two handles at once.
    bool tracked;
    // Its files are devices: they have no size, accept any offset and never move it.
    bool devices;
};

// What /proc/fsstat reports for a mount, in units of block_bytes; a filesystem without a fixed
// number of nodes reports 0 for both node counts.
struct VolumeCounts
{
    uint32_t block_bytes;
    uint64_t total_blocks;
    uint64_t free_blocks;
    uint64_t total_nodes;
    uint64_t free_nodes;
};

// A driver's directory cursor stays below this; the VFS keeps its mount points above it.
constexpr uint64_t DirectoryCursorLimit = uint64_t{1} << 63;

// What StatChain gives each node of a path to, in order. There is no buffer of nodes: a path has
// up to 512 components, so the check keeps what its rule needs.
class ChainCheck
{
public:
    // last: the node is the path's final component. false stops the walk.
    virtual bool Node(const Security::ChainNode& node, bool last) = 0;

protected:
    ChainCheck() = default;
    ~ChainCheck() = default;
};

enum class ChainEnd : uint8_t
{
    Whole,
    // The final component is absent; every node before it was given.
    Missing,
    // A component before the last is not a directory or is absent.
    NotDirectory,
    // The check refused a node.
    Stopped,
    // The driver could not read a node; LastError says why.
    Failed,
};

// Operations a driver leaves out fail.
class Driver
{
public:
    constexpr explicit Driver(Properties properties)
        : properties(properties), mounted_read_only(properties.read_only)
    {
    }
    Driver(const Driver&) = delete;
    Driver& operator=(const Driver&) = delete;
    Driver(Driver&&) = delete;
    Driver& operator=(Driver&&) = delete;

    const Properties& Attributes() const
    {
        return properties;
    }

    // The VFS calls it before adding the driver to the tree; false refuses the mount. Read-only
    // properties keep it read-only whatever mode asks.
    bool PrepareMount(MountMode mode);
    // Read-only by its properties, by how it was last mounted, or because its filesystem refuses
    // writes. Other volumes' modes are read without their locks, as /proc/mounts does.
    bool IsMountedReadOnly() const
    {
        return mounted_read_only.load(std::memory_order_relaxed);
    }
    // Held by the VFS around every call on the driver, so one task at a time uses it; drivers that
    // share state share a lock.
    virtual Sync::VolumeMutex& VolumeLock();
    // Changes a mounted driver's mode as a fresh mount of that mode would set it. The VFS handles
    // read-only properties and devices first. false: LastError says why, SyscallErrorReadOnly when
    // read-write was asked of a medium that refuses writes, which leaves it mounted read-only.
    bool Remount(MountMode mode);
    // After any call that may have made the medium refuse writes: the mount is read-only from
    // then on.
    void RefreshMode();
    // A read-write Remount would replay a journal, changing what open files read.
    virtual bool RemountReplays();

    virtual bool Open(const char* path, Node* node, uint64_t* size);
    // Any file, directory or link, "" for the root; links are not followed.
    virtual bool Stat(const char* path, FileInfo* info);
    // The root, then each component of path in order, each given to check as the node Stat would
    // report; a link is never followed. Under the volume lock, like every other call. The default
    // is Stat per prefix.
    virtual ChainEnd StatChain(const char* path, ChainCheck& check);
    // An open file; the VFS fills in the size from the handle.
    virtual bool StatNode(const Node& node, FileInfo* info);
    virtual bool Read(const Node& node, uint64_t size, uint64_t offset, void* buffer,
                      uint64_t length, uint64_t* bytes_read);
    virtual void Close(const Node& node);
    virtual bool Create(const char* path, const Creation& creation, Node* node, uint64_t* size);
    // offset is at most *size. Updates *size; *bytes_written may be short when space runs out.
    // reserve: the call may take the blocks kept for uid 0.
    virtual bool Write(Node* node, uint64_t* size, uint64_t offset, const void* buffer,
                       uint64_t length, uint64_t* bytes_written, bool reserve);
    virtual bool Truncate(Node* node, uint64_t* size, uint64_t new_size);
    virtual bool Remove(const char* path);
    virtual bool MakeDirectory(const char* path, const Creation& creation);
    virtual bool RemoveDirectory(const char* path);
    // Both paths are on this filesystem. An existing to of the same kind (a directory only if
    // empty) is replaced as part of the same change.
    virtual bool Rename(const char* from, const char* to, bool reserve);
    virtual bool IsDirectory(const char* path);
    virtual bool ReadDirectory(const char* path, uint32_t index, DirectoryEntry* entry);
    // Up to capacity entries from *cursor: 0 at the start, then the driver's own, below 2^63. A
    // caller may hand in any value, or one from before the directory changed. Returns 0 or a
    // syscall error; no entry and no error is the end. *cursor ends past the entries written, so
    // after an error that follows some, the next call meets it again. An entry that stays for a
    // whole walk is given exactly once. The default counts by ReadDirectory's index, which keeps
    // that only for a directory whose entries do not move.
    virtual uint64_t ReadDirectoryFrom(const char* path, uint64_t* cursor, DirectoryEntry* entries,
                                       uint32_t capacity, uint32_t* count);
    virtual bool IsReadOnly(const char* path);
    // A file that takes writes even though the mount is read-only: a request whose reply is read
    // back from the same handle (/proc/nicdbg).
    virtual bool IsRequestFile(const char* path);
    virtual bool IsRequestNode(const Node& node);
    // Whether the filesystem can hold this kind of link at all, written or not.
    virtual bool SupportsLinks(LinkKind kind);
    // For the VFS path walk: the end of the first component of path that is a symbolic link,
    // walking from the root and stopping at a missing component or a file. Every component is a
    // plain name, without "." or "..".
    virtual bool FindLink(const char* path, uint32_t* link_end);
    // The target of the symbolic link at path into buffer, as much as capacity holds, without a
    // terminator; *length receives the target's whole length. Fails for anything but a link.
    virtual bool ReadLink(const char* path, char* buffer, uint32_t capacity, uint32_t* length);
    // A new symbolic link at path holding target as given; path must not exist.
    virtual bool SymbolicLink(const char* path, const char* target, const Creation& creation);
    // A second name, to, for the file at from; to must not exist.
    virtual bool Link(const char* from, const char* to, bool reserve);
    // Whether owner, group and mode are stored, so SetAttributes can change them.
    virtual bool StoresAttributes() const;
    // Whether nothing stored decides access (docs/design/security.md D9): FAT16, and a volume
    // after SquashTo.
    virtual bool IsSquashed() const;
    // Whether set-ID bits count on this volume whatever its mount flags say: the initramfs, which
    // holds only what the boot image shipped (docs/design/security.md D5).
    virtual bool CarriesSetId() const;
    // Every node reports owner as its user and group, with fixed modes cut by 077; stored owners
    // and modes are left alone and grant nothing, new nodes are stored as uid 0. The VFS calls it
    // while mounting with MountOwner, and Unsquash when the mount ends. false: this driver cannot.
    virtual bool SquashTo(uint32_t owner);
    virtual void Unsquash();
    // The path itself, a link not followed.
    virtual bool SetAttributes(const char* path, const AttributeChange& change);
    // Changes the open file's attributes as SetAttributes does a path's. Default: false.
    virtual bool SetNodeAttributes(const Node& node, const AttributeChange& change);
    // The set-ID bits of the open regular file are off, durably, when it returns true; also those
    // an earlier change dropped. Default: true, for a driver that stores none.
    virtual bool ClearSetIdBits(const Node& node);
    // Makes everything written so far durable.
    virtual bool Sync();
    // Makes everything durable and leaves the medium as an unmounted volume would be. The VFS
    // calls it when it removes the mount and at shutdown. false: the mount stays (LastError says
    // why).
    virtual bool Detach();
    // Wants Sync every Writeback::IntervalSeconds while mounted.
    virtual bool SyncsInBackground() const;
    // The medium is gone: every call fails with SyscallErrorInputOutput, whatever the path.
    virtual bool Dead() const;
    // The volume's space and node counts; false for a driver with none (archive, devices, /proc)
    // or a volume that cannot say.
    virtual bool Counts(VolumeCounts* counts);
    // Why the call that just failed did, as a User::SyscallError code; drivers that cannot say
    // give SyscallErrorFailed.
    virtual uint64_t LastError();

protected:
    ~Driver() = default;

    // For drivers whose medium decides whether they take writes: reopens it for mode and sets
    // *writable. false leaves the driver unusable until it is opened again.
    virtual bool OpenForMount(MountMode mode, bool* writable);
    // Reopens or switches the medium for a remount to mode and sets *writable.
    virtual bool ReopenForRemount(MountMode mode, bool* writable);
    // The medium was asked to take writes and no longer does.
    virtual bool RefusesWrites() const;
    // For a medium that is gone: the mount shows read-only at once, from any task.
    void ForceReadOnly();

private:
    Properties properties;
    std::atomic<bool> mounted_read_only;
    Sync::VolumeMutex own_lock;
};

// driver.ReadDirectoryFrom, trusting neither number it gives back: more than capacity entries,
// or a cursor at DirectoryCursorLimit or above, is an I/O error.
uint64_t ReadDirectoryChecked(Driver& driver, const char* path, uint64_t* cursor,
                              DirectoryEntry* entries, uint32_t capacity, uint32_t* count);

} // namespace FeatherOS::Filesystem

#endif
