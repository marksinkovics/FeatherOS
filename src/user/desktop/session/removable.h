#ifndef FEATHEROS_USER_DESKTOP_SESSION_REMOVABLE_H
#define FEATHEROS_USER_DESKTOP_SESSION_REMOVABLE_H

#include <stddef.h>
#include <stdint.h>
#include <string>
#include <string_view>

namespace FeatherOS::Desktop::Session
{

// Security 5.10, I11, T26: what `desktop` asks of the kernel for a removable volume. A volume's
// label is text of an untrusted disk: it names the mount point only after MediaName cleaned it.
constexpr char MediaRoot[] = "/media";
constexpr size_t MaxDiskNameLength = 15;
constexpr size_t MaxLabelLength = 32;
// A label and a suffix such as "-12".
constexpr size_t MaxMediaNameLength = MaxLabelLength + 3;
constexpr size_t MaxMountPointLength = sizeof(MediaRoot) + MaxMediaNameLength + 1;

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
    std::string_view label; // the kernel's, decoded; cleaned by MediaName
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

// The label, or the disk's name for a label that is empty, longer than MaxLabelLength, holds a
// `/` or a control byte, or starts with `.`.
std::string MediaName(std::string_view label, std::string_view disk);

// The target is /media/<MediaName>, with "-2", "-3", ... while /proc/mounts has that point taken;
// the owner is the asking session's user. False with no name free.
bool PlanMount(const RemovableVolume& volume, const RemovablePeer& peer, uint32_t session_user,
               std::string_view mounts, MountPlan* plan);

// A point `PlanMount` could make: one component under /media of what MediaName allows.
bool IsMediaMountPoint(std::string_view path);

// A /proc/mounts or /proc/partitions word with its `\ooo` escapes decoded.
std::string UnescapeWord(std::string_view word);

// The decoded point under /media where /proc/mounts has source mounted; empty if none.
std::string MediaPointOf(std::string_view mounts, std::string_view source);

// docs/design/removable-mount.md. What /proc/partitions says of a name: only a partition (or, for
// `whole`, the disk itself) of a disk listed as removable and not ejected counts.
struct RemovableListing
{
    bool found = false;
    char type[MaxDiskNameLength + 1] = {}; // the kernel's filesystem name, empty for a whole disk
    std::string label;                     // decoded, empty without one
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
