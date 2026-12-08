#ifndef FEATHEROS_USER_AUTH_MIGRATION_H
#define FEATHEROS_USER_AUTH_MIGRATION_H

#include <stddef.h>
#include <stdint.h>

// The one-time tightening of a disk from before owners and modes were enforced
// (docs/design/security.md 7.3, Q5). The disk's content is not trusted: no link is followed,
// nothing on another volume is touched, and the walk is bounded. security-version says how far it
// got, and every step can be repeated, so a boot that stops anywhere is finished by a later one.
namespace FeatherOS::User::Auth
{

// Who /home's old contents are given to: `feather`, as first_accounts has it.
constexpr uint32_t HomeUser = 1000;
constexpr uint32_t KeepOwner = UINT32_MAX;

// What security-version holds: S6a's accounts, then listed but not applied, then done.
extern const char PendingSecurityVersion[];
extern const char ListedSecurityVersion[];
extern const char MigratedSecurityVersion[];

constexpr size_t MigrationPathCapacity = 1024;
constexpr unsigned MigrationMaximumDepth = 64;
constexpr uint32_t MigrationMaximumEntries = 1U << 20;
// Lines listed for what is in /home. The rest of the list is never cut.
constexpr uint32_t MigrationShownLines = 100;

struct NodeInfo
{
    // The type and permission bits of st_mode.
    uint32_t mode;
    uint32_t user;
    uint32_t group;
    uint64_t links;
    uint64_t device;
};

enum class Left
{
    Nothing,
    // A link in a system directory: kept, never followed.
    Link,
    SetIdBits,
    // Another name of it may be anywhere, /bin/ls included.
    HardLinked,
    // Not FeatherOS's own: what another system or user made keeps its owner.
    OtherOwner,
};

struct Decision
{
    bool set_owner;
    uint32_t user;
    uint32_t group;
    bool set_mode;
    // The mode afterwards, also when it is only the change of owner that drops bits.
    uint32_t mode;
    bool descend;
    Left left;
};

// For `/`, its directories and everything in /bin, /sbin and /etc. privileged_name is a `sudo`,
// `su` or `passwd` in /bin or /sbin.
Decision DecideSystem(const NodeInfo& info, bool privileged_name);
// For what is in /home.
Decision DecideHome(const NodeInfo& info);

// What the walk does to the system. Paths are absolute; the int results are 0 or an errno value.
class MigrationSystem
{
public:
    // lstat.
    virtual int Look(const char* path, NodeInfo* info) = 0;
    virtual int OpenDirectory(const char* path, void** directory) = 0;
    // *name is null past the last entry.
    virtual int NextName(void* directory, const char** name) = 0;
    virtual void CloseDirectory(void* directory) = 0;
    // lchown, KeepOwner keeping that half. Both kept changes nothing but still fails with EROFS on
    // a read-only volume and EPERM on one that stores no owners.
    virtual int SetOwner(const char* path, uint32_t user, uint32_t group) = 0;
    // Never called on a link.
    virtual int SetMode(const char* path, uint32_t mode) = 0;
    virtual int Remove(const char* path) = 0;
    virtual int MakeDirectory(const char* path, uint32_t mode) = 0;
    // security-version, at most capacity bytes of it.
    virtual int ReadVersion(char* text, size_t capacity, size_t* length) = 0;
    // Atomically.
    virtual int WriteVersion(const char* text) = 0;
    virtual void Print(const char* line) = 0;
    // Shows prompt and waits a while for a key; false when none came.
    virtual bool WaitForKey(const char* prompt) = 0;

protected:
    ~MigrationSystem() = default;
};

enum class Migration
{
    // Done before, or there is no version to go by.
    NotNeeded,
    // security-version says 2 now.
    Done,
    // Listed; the next boot applies it.
    Deferred,
    ReadOnly,
    // Something could not be done; a later boot tries again.
    Failed,
};

Migration RunMigration(MigrationSystem& system);

} // namespace FeatherOS::User::Auth

#endif
