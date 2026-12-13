#ifndef FEATHEROS_USER_DESKTOP_SESSION_REMOVABLE_H
#define FEATHEROS_USER_DESKTOP_SESSION_REMOVABLE_H

#include <stddef.h>
#include <stdint.h>
#include <string>
#include <string_view>

namespace FeatherOS::Desktop::Session
{

// Security 5.10, I11, T26: what `desktop` asks of the kernel for a removable volume. A volume's
// label is text of an untrusted disk, so it is a value to show and never an input of any path.
constexpr char MediaRoot[] = "/media";
constexpr size_t MaxDiskNameLength = 15;
constexpr size_t MaxMountPointLength = sizeof(MediaRoot) + MaxDiskNameLength + 1;

struct RemovablePeer
{
    // False when the kernel gave no credentials, whatever the other fields say.
    bool valid = false;
    uint32_t real_user = 0;
    uint64_t rights = 0;
    bool set_id = false; // CredentialSetId at accept
    bool view = false;   // a confined app
};

struct RemovableVolume
{
    std::string_view disk;  // the kernel's name, "sda1"
    std::string_view type;  // the kernel's filesystem name, "ext4", "fat16"
    std::string_view label; // shown to the user, never used
};

struct MountPlan
{
    char source[MaxDiskNameLength + 1] = {};
    char target[MaxMountPointLength] = {};
    char type[MaxDiskNameLength + 1] = {};
    // User::Mount* flags for the Mount syscall: always MountNoExecute and MountOwner with `owner`,
    // never MountSetuid. FAT16 needs MountOwner too: without it the user sees uid 0 and cannot
    // write.
    uint64_t flags = 0;
    uint32_t owner = 0;
};

enum class MountVerdict : uint8_t
{
    Allowed,
    Refused,
    // The credentials of a set-id start say nothing about the program that now runs.
    Disconnect,
};

// Letters and digits, a letter first, at most MaxDiskNameLength: no `/`, `.` or empty name.
bool ValidDiskName(std::string_view name);

// Power, the session's real uid (never 0, nor the "nobody" number), no view and no set-id start.
MountVerdict JudgeMountRequest(const RemovablePeer& peer, uint32_t session_user);

// Only the disk's name and type decide the plan; the owner is the asking session's user.
bool PlanMount(const RemovableVolume& volume, const RemovablePeer& peer, uint32_t session_user,
               MountPlan* plan);

// The same name check for what is mounted and ejected: only a point `PlanMount` would make.
bool IsMediaMountPoint(std::string_view path);

// docs/design/removable-mount.md. What /proc/partitions says of a name: only a partition (or, for
// `whole`, the disk itself) of a disk listed as removable and not ejected counts.
struct RemovableListing
{
    bool found = false;
    char type[MaxDiskNameLength + 1] = {}; // the kernel's filesystem name, empty for a whole disk
};
RemovableListing FindRemovable(std::string_view partitions, std::string_view name, bool whole);

struct PathFacts
{
    bool exists = false;
    bool directory = false; // by lstat: a link is not one
    uint32_t owner = 0;
    uint32_t mode = 0; // the permission bits
};

// What the executor asks of the system; every int is 0 or an errno.
class RemovableHost
{
public:
    RemovableHost() = default;
    RemovableHost(const RemovableHost&) = delete;
    RemovableHost& operator=(const RemovableHost&) = delete;
    virtual ~RemovableHost() = default;

    virtual std::string Partitions() = 0;
    virtual std::string Mounts() = 0;
    virtual PathFacts Inspect(const char* path) = 0;
    virtual int MakeDirectory(const char* path) = 0;
    virtual int RemoveDirectory(const char* path) = 0;
    virtual int Mount(const MountPlan& plan) = 0;
    virtual int Unmount(const char* target) = 0;
    virtual int Eject(const char* disk) = 0;
};

enum class RemovableResult : uint8_t
{
    Done,
    Refused,
    Failed,
    Disconnect,
};

struct RemovableOutcome
{
    RemovableResult result = RemovableResult::Refused;
    int error = 0; // for Failed
};

// `action` is a RemovableMount, RemovableUnmount or RemovableEject (session_wire.h).
RemovableOutcome ExecuteRemovable(uint32_t action, std::string_view disk, const RemovablePeer& peer,
                                  uint32_t session_user, RemovableHost& host);

} // namespace FeatherOS::Desktop::Session

#endif
