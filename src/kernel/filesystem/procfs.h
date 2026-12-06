#ifndef FEATHEROS_FILESYSTEM_PROCFS_H
#define FEATHEROS_FILESYSTEM_PROCFS_H

#include "kernel/filesystem/filesystem.h"
#include "kernel/memory/regions.h"
#include "kernel/security/credentials.h"

#include <stddef.h>
#include <stdint.h>

// The generated files mounted at /proc: "meminfo", "stat", "mounts", "usb", "kmsg", and a directory
// per process holding "status" and "maps". Paths are relative to the mount ("" is the root). A
// file's text is made when it is opened, so a reader sees one consistent snapshot.
namespace FeatherOS::Procfs
{

constexpr size_t MaximumFileSize = 1024;
// "kmsg" is the kernel log's 64 KiB ring and a NUL; its size is reported as 0 like Linux's.
constexpr size_t MaximumKernelLogFileSize = 64 * 1024 + 1;
// "partitions" lists up to eight disks and 32 volumes.
constexpr size_t MaximumPartitionsFileSize = 2048;
// "mounts" holds up to 16 lines of at most 15 + 1023 + 16 + 12 bytes (source, point, type, the
// rest); its size is reported as 0 like Linux's.
constexpr size_t MaximumMountsFileSize = 20 * 1024;
constexpr uint32_t MaximumCpus = 16;
// "maps" lists the image, the heap, every stack slot and every region: at most 2 + 16 + 256 lines
// of 66 bytes; its size is reported as 0 like Linux's.
constexpr uint32_t MaximumMapEntries = 2 + User::MaximumThreads + Memory::MaximumRegions;
constexpr size_t MaximumMapsFileSize = 20 * 1024;

struct ProcessStatus
{
    char name[40];
    // A Linux-style state letter: R running or ready, S sleeping or blocked, Z exited.
    char state;
    uint64_t process_id;
    uint64_t parent_id;
    uint64_t group;
    uint64_t pages;
    // Frames of the memory objects the process sized; they count against page_limit separately.
    uint64_t object_pages;
    uint64_t page_limit;
    uint64_t open_files;
    // Time spent running, on any CPU, the CPU it last ran on, and when it started, as uptime.
    uint64_t cpu_milliseconds;
    uint32_t last_cpu;
    uint64_t start_milliseconds;
    // Threads still running, the main one included; CPU time counts every thread.
    uint32_t threads;
    // The credentials as of the read (docs/design/security.md 4.5): the ids, the supplementary
    // groups, the rights checks see, and whether a view confines the process.
    uint32_t real_user;
    uint32_t user;
    uint32_t saved_user;
    uint32_t real_group;
    uint32_t effective_group;
    uint32_t saved_group;
    uint32_t group_count;
    uint32_t groups[User::MaximumGroups];
    uint64_t rights;
    bool confined;
    // Who /proc/<pid> belongs to (D8): uid 0 while any id is 0 or a set-id program began the
    // process, else the effective user; its group is the effective one, 0 for uid 0.
    uint32_t owner;
    uint32_t owner_group;
};

// Copies what "status" shows of a process's credentials: the three ids of each kind, the groups and
// the rights checks see (not what the process may hold).
void SetCredentials(ProcessStatus* status, const Security::Credentials& credentials);

// The permission bits and owner /proc reports for a node. Nothing enforces them yet.
struct Attributes
{
    uint32_t mode;
    uint32_t owner;
    uint32_t group;
};

enum class MapKind : uint8_t
{
    Image,
    Heap,
    Stack,
    Anonymous,
    Object,
};

// A mapped range of a process, readable and, as the flags say, writable and executable.
struct MapEntry
{
    uint64_t start;
    uint64_t end;
    // For an object, the length of its memory object.
    uint64_t object_pages;
    MapKind kind;
    bool writable;
    bool executable;
};

struct MemoryStatus
{
    uint64_t total_bytes;
    uint64_t free_bytes;
    uint64_t kernel_heap_bytes;
    uint64_t tmp_bytes;
    uint64_t cached_bytes;
    // Frames of every memory object.
    uint64_t shared_bytes;
};

struct SystemStatus
{
    uint64_t uptime_milliseconds;
    uint32_t cpu_count;
    // How long each CPU ran tasks rather than idling.
    uint64_t busy_milliseconds[MaximumCpus];
    // Credentials objects alive in the kernel (Security::LiveCount), for leak checks.
    uint64_t credential_objects;
};

struct MountStatus
{
    // VFS::DescribeMount points it at source_text, so the name outlives the mount.
    const char* source;
    const char* type;
    char point[User::MaximumPathLength];
    bool read_only;
    char source_text[16];
};

// The kernel's process table, memory counters and mounts, which the host tests replace.
struct Source
{
    // The index-th live process; false past the last one.
    bool (*process_at)(uint32_t index, uint64_t* process_id);
    bool (*process_status)(uint64_t process_id, ProcessStatus* status);
    void (*memory_status)(MemoryStatus* status);
    void (*system_status)(SystemStatus* status);
    // The index-th mount in mount order; false past the last one.
    bool (*mount_at)(uint32_t index, MountStatus* status);
    // Writes the USB devices' lines, whole ones only, into the buffer; returns the text's length.
    size_t (*usb_devices)(char* buffer, size_t capacity);
    // Writes a snapshot of the kernel log's newest whole lines that fit; returns its length.
    size_t (*kernel_log)(char* buffer, size_t capacity) = nullptr;
    // Writes /proc/partitions' lines, whole ones only; returns the text's length.
    size_t (*partitions)(char* buffer, size_t capacity) = nullptr;
    // Writes the process's ranges in address order, at most `capacity` of them, and their number
    // into *count; false when the process is gone.
    bool (*process_maps)(uint64_t process_id, MapEntry* entries, uint32_t capacity,
                         uint32_t* count) = nullptr;
};

void SetSource(const Source& source);
// The buffer size Generate needs for path.
size_t FileCapacity(const char* path);
// Writes the file's text into buffer (FileCapacity(path) bytes) and its length into *length.
bool Generate(const char* path, char* buffer, size_t* length);
bool IsDirectory(const char* path);
// Whether path exists, with its number for stat and whether it is a directory.
bool Find(const char* path, uint64_t* serial_number, bool* directory);
bool ReadDirectory(const char* path, uint32_t index, Filesystem::DirectoryEntry* entry);
// Of an existing path, or of the node a stat number names (the reverse of Find's number); false
// for a path that does not exist or a number that names nothing.
bool AttributesOf(const char* path, Attributes* attributes);
bool AttributesOfNumber(uint64_t serial_number, Attributes* attributes);

} // namespace FeatherOS::Procfs

#endif
