#ifndef FEATHEROS_FILESYSTEM_PROCFS_H
#define FEATHEROS_FILESYSTEM_PROCFS_H

#include "kernel/filesystem/filesystem.h"
#include "kernel/memory/regions.h"
#include "kernel/security/credentials.h"

#include <stddef.h>
#include <stdint.h>

// The generated files mounted at /proc: "meminfo", "stat", "mounts", "usb", "kmsg", "partitions",
// "fsstat", "diskstats", "netstat", "accounts", "power", "acpi", "battery", "perf", "entropy",
// "clock", "crashes", and a directory per process holding "status", "maps" and "view". Paths are
// relative to the mount ("" is the root). A file's text is made when it is opened, so a reader sees
// one consistent snapshot.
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
// "fsstat" holds up to 16 lines of a point of at most 1023 bytes (four times that escaped), five
// numbers and "ro"; a line that does not fit is left out. Its size is reported as 0 like Linux's.
constexpr size_t MaximumFsstatFileSize = 20 * 1024;
// "diskstats" holds a line per disk, at most 16, of a name, a sector size and two counters.
constexpr size_t MaximumDiskstatsFileSize = 2048;
constexpr size_t MaximumPerfFileSize = 24576;
// "crashes" is the kernel's list of the last eight user programs a fault or fatal signal ended.
constexpr size_t MaximumCrashesFileSize = 8 * 1024;
// "accounts" holds one line for uid 0 and one for each of 32 accounts, of at most 84 bytes; its
// size is reported as 0 like Linux's.
constexpr size_t MaximumAccountsFileSize = 33 * 84 + 1;
// "acpi" is the firmware's tables, raw, one after another, for uid 0; whole tables up to this
// size. Its size is reported as 0.
constexpr size_t MaximumFirmwareTablesFileSize = 1024 * 1024;
// "nicdbg" holds the reply to the last request written to the handle (E1000eNic::Debug).
constexpr size_t MaximumRequestFileSize = 3072;
constexpr uint32_t MaximumCpus = 16;
// "maps" lists the image, the heap, every stack slot and every region: at most 2 + 16 + 256 lines
// of 66 bytes; its size is reported as 0 like Linux's.
constexpr uint32_t MaximumMapEntries = 2 + User::MaximumThreads + Memory::MaximumRegions;
constexpr size_t MaximumMapsFileSize = 20 * 1024;
// "view" holds up to 16 lines of "rwx ", a path of at most 1023 bytes and a newline.
constexpr size_t MaximumViewFileSize = 17 * 1024;

struct ProcessStatus
{
    char name[40];
    // A Linux-style state letter: R running or ready, S sleeping or blocked, Z exited.
    char state;
    uint64_t process_id;
    uint64_t parent_id;
    uint64_t group;
    uint64_t pages;
    uint64_t peak_pages;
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
    // The process's view origin (docs/design/folder-grants.md D9); 0 when unconfined.
    uint64_t view_origin;
    // CredentialSetId: the process began as a set-id program.
    bool set_id;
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
    bool no_execute;
    bool setuid;
    bool owned;
    uint32_t owner;
    char source_text[16];
};

struct VolumeStatus
{
    char point[User::MaximumPathLength];
    uint32_t block_bytes;
    uint64_t total_blocks;
    uint64_t free_blocks;
    uint64_t total_nodes;
    uint64_t free_nodes;
    bool read_only;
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
    // The live process with the lowest id of at least minimum_id; false past the last one.
    bool (*process_from)(uint64_t minimum_id, uint64_t* process_id) = nullptr;
    // The index-th mount's space counts, in mount order; false past the last one. It takes the
    // volume's lock, so the caller holds none.
    bool (*volume_at)(uint32_t index, VolumeStatus* status) = nullptr;
    // Write /proc/diskstats' and /proc/netstat's lines, whole ones only; return the text's length.
    // Neither takes a lock a driver's transfer path takes (D32, I22).
    size_t (*disk_stats)(char* buffer, size_t capacity) = nullptr;
    size_t (*network_stats)(char* buffer, size_t capacity) = nullptr;
    // Writes the process's view, NUL-terminated, into a buffer of `capacity` bytes (empty for a
    // process without one); false when the process is gone.
    bool (*process_view)(uint64_t process_id, char* buffer, size_t capacity) = nullptr;
    // Writes /proc/accounts' lines, whole ones only; returns the bytes written. It takes only the
    // accounts lock, which is innermost.
    uint64_t (*accounts)(char* buffer, uint64_t capacity) = nullptr;
    // Writes /proc/power's text; returns its length.
    size_t (*power_events)(char* buffer, size_t capacity) = nullptr;
    // Copies the firmware's tables; returns the bytes written, or for a null buffer the length
    // they need.
    uint64_t (*firmware_tables)(uint8_t* buffer, uint64_t capacity) = nullptr;
    // Writes /proc/battery's text; returns its length.
    size_t (*battery)(char* buffer, size_t capacity) = nullptr;
    // Writes /proc/perf's lines (src/kernel/perf.h); returns the length.
    size_t (*perf)(char* buffer, size_t capacity) = nullptr;
    // Write /proc/entropy's and /proc/clock's text; return the length.
    size_t (*entropy)(char* buffer, size_t capacity) = nullptr;
    size_t (*clock)(char* buffer, size_t capacity) = nullptr;
    // Writes /proc/crashes' text (src/kernel/crash_log.h); returns the length.
    size_t (*crashes)(char* buffer, size_t capacity) = nullptr;
};

// Runs a request written to /proc/nicdbg and writes the NUL-terminated reply; returns its length.
// It sleeps. Only a FEATHEROS_PROBE kernel has the file; elsewhere this is ignored.
using RequestHandler = size_t (*)(const char* request, size_t request_length, char* reply,
                                  size_t capacity);

void SetSource(const Source& source);
// The buffer size Generate needs for path.
size_t FileCapacity(const char* path);
// Writes the file's text into buffer (FileCapacity(path) bytes) and its length into *length.
bool Generate(const char* path, char* buffer, size_t* length);
bool IsDirectory(const char* path);
// Whether Generate calls Source::volume_at for path.
bool ReadsVolumes(const char* path);
// Whether path exists, with its number for stat and whether it is a directory.
bool Find(const char* path, uint64_t* serial_number, bool* directory);
bool ReadDirectory(const char* path, uint32_t index, Filesystem::DirectoryEntry* entry);
// Whether path is the root and the source can list it by process id, so that a process that exits
// during a walk makes it skip no other.
bool ListsById(const char* path);
// Driver::ReadDirectoryFrom for such a root.
void ReadRootFrom(uint64_t* cursor, Filesystem::DirectoryEntry* entries, uint32_t capacity,
                  uint32_t* count);
// Of an existing path, or of the node a stat number names (the reverse of Find's number); false
// for a path that does not exist or a number that names nothing.
bool AttributesOf(const char* path, Attributes* attributes);
bool AttributesOfNumber(uint64_t serial_number, Attributes* attributes);
void SetRequestHandler(RequestHandler handler);
// The one file that takes writes on the read-only mount, by path or by Find's number; it is not
// listed, and its mode (0600, uid 0) is what keeps others out.
bool IsRequestFile(const char* path);
bool IsRequestNumber(uint64_t serial_number);
// Runs a request written to it; the reply replaces the handle's text. Returns the reply's length.
size_t RunRequest(const char* request, size_t request_length, char* reply, size_t capacity);

} // namespace FeatherOS::Procfs

#endif
