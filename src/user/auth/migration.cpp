#include "user/auth/migration.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

namespace FeatherOS::User::Auth
{

const char PendingSecurityVersion[] = "1\n";
const char ListedSecurityVersion[] = "1 listed\n";
const char MigratedSecurityVersion[] = "2\n";

namespace
{

constexpr uint32_t PermissionBits = 07777;
constexpr uint32_t SetIdMask = 06000;
constexpr uint32_t HomeMode = 0755;
constexpr size_t LineSize = MigrationPathCapacity + 128;
constexpr char HomeDirectory[] = "/home";
constexpr char FeatherHome[] = "/home/feather";
constexpr char ServiceDirectory[] = "/etc/init.d/";
constexpr char DisabledPath[] = "/etc/init.disabled";
constexpr const char* SystemTrees[] = {"/bin", "/sbin", "/etc"};
// Of `/`: not tightened, or walked whole as a tree.
constexpr const char* NotTopDirectories[] = {"home", "tmp", "media", "bin", "sbin", "etc"};
constexpr const char* PrivilegedPaths[] = {"/bin/sudo",  "/bin/su",  "/bin/passwd",
                                           "/sbin/sudo", "/sbin/su", "/sbin/passwd"};

enum class Area
{
    System,
    Home,
};

struct Walk
{
    MigrationSystem& system;
    bool apply;
    // Whether this pass lists; a pass that applies a list already shown only reports failures.
    bool list;
    uint64_t device;
    uint32_t changes;
    uint32_t failures;
    uint32_t left;
    uint32_t entries;
    uint32_t shown_home;
    uint32_t hidden;
    bool announced;
    char path[MigrationPathCapacity];
};

// Names come from the disk: no byte of one may move the cursor or hide a line.
__attribute__((format(printf, 2, 3))) void Print(Walk& walk, const char* format, ...)
{
    if (!walk.announced)
    {
        walk.system.Print("init: tightening the owners and modes of this disk, once");
        walk.announced = true;
    }
    char line[LineSize];
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(line, sizeof(line), format, arguments);
    va_end(arguments);
    for (char* at = line; *at != '\0'; ++at)
    {
        const auto byte = static_cast<unsigned char>(*at);
        if (byte < 0x20 || byte >= 0x7f)
        {
            *at = '?';
        }
    }
    walk.system.Print(line);
}

void Fail(Walk& walk, const char* what, const char* path, int error)
{
    ++walk.failures;
    Print(walk, "init: cannot %s %s: %s", what, path, strerror(error));
}

// Only /home's lines are cut: the key must not approve a change to the system that was not shown.
bool ShowLine(Walk& walk, Area area)
{
    if (!walk.list)
    {
        return false;
    }
    if (area == Area::Home && walk.shown_home++ >= MigrationShownLines)
    {
        ++walk.hidden;
        return false;
    }
    return true;
}

void Leave(Walk& walk, const char* path, const char* why, Area area)
{
    ++walk.left;
    if (ShowLine(walk, area))
    {
        Print(walk, "init: leave %s: %s", path, why);
    }
}

bool ShowChange(Walk& walk, Area area)
{
    ++walk.changes;
    return ShowLine(walk, area);
}

bool IsPrivilegedPath(const char* path)
{
    for (const char* privileged : PrivilegedPaths)
    {
        if (strcmp(path, privileged) == 0)
        {
            return true;
        }
    }
    return false;
}

// A privileged name that is not a file of its own: taking the bits would take them from another
// name, or not at all, so the name goes.
bool MustRemove(const char* path, const NodeInfo& info)
{
    return IsPrivilegedPath(path) && !S_ISDIR(info.mode) && (!S_ISREG(info.mode) || info.links > 1);
}

void Carry(Walk& walk, const NodeInfo& info, const Decision& decision, Area area)
{
    const char* path = walk.path;
    if (decision.set_owner || decision.set_mode)
    {
        if (ShowChange(walk, area))
        {
            const uint32_t before = info.mode & PermissionBits;
            const uint32_t user = decision.set_owner ? decision.user : info.user;
            const uint32_t group = decision.group == KeepOwner ? info.group : decision.group;
            Print(walk, "init: change %s: owner %u:%u -> %u:%u, mode %04o -> %04o", path, info.user,
                  info.group, user, decision.set_owner ? group : info.group, before, decision.mode);
        }
        if (walk.apply)
        {
            if (decision.set_owner)
            {
                const int error = walk.system.SetOwner(path, decision.user, decision.group);
                if (error != 0)
                {
                    Fail(walk, "change the owner of", path, error);
                    return;
                }
            }
            if (decision.set_mode)
            {
                const int error = walk.system.SetMode(path, decision.mode);
                if (error != 0)
                {
                    Fail(walk, "change the mode of", path, error);
                }
            }
        }
    }
    switch (decision.left)
    {
    case Left::Nothing:
        break;
    case Left::Link:
        Leave(walk, path, "a link, not followed", area);
        break;
    case Left::SetIdBits:
        Leave(walk, path, "its set-id bits stay", area);
        break;
    case Left::HardLinked:
        Leave(walk, path, "more than one link, stays uid 0's", area);
        break;
    case Left::OtherOwner:
        Leave(walk, path, "not uid 0's, nothing in it changes", area);
        break;
    }
}

// walk.path is a node on the root's volume; applies its area's rule to it, and says whether its
// entries are to be walked too.
bool Handle(Walk& walk, const NodeInfo& info, Area area)
{
    if (area == Area::Home)
    {
        const Decision decision = DecideHome(info);
        Carry(walk, info, decision, area);
        return decision.descend;
    }
    if (MustRemove(walk.path, info))
    {
        return false;
    }
    if (walk.list && (strncmp(walk.path, ServiceDirectory, sizeof(ServiceDirectory) - 1) == 0 ||
                      strcmp(walk.path, DisabledPath) == 0))
    {
        Print(walk, "init: service file on this disk: %s", walk.path);
    }
    const Decision decision = DecideSystem(info, IsPrivilegedPath(walk.path));
    Carry(walk, info, decision, area);
    return decision.descend;
}

// Appends name to walk.path's first length bytes. False when it does not fit.
bool Append(Walk& walk, size_t length, const char* name)
{
    const size_t slash = length > 1 ? 1 : 0;
    const size_t size = strlen(name);
    if (length + slash + size >= sizeof(walk.path))
    {
        return false;
    }
    if (slash != 0)
    {
        walk.path[length] = '/';
    }
    memcpy(walk.path + length + slash, name, size + 1);
    return true;
}

// Calls each(name) for the usable entries of walk.path's first length bytes.
template <typename Each> void ForEachName(Walk& walk, size_t length, Each each)
{
    walk.path[length] = '\0';
    void* directory = nullptr;
    int error = walk.system.OpenDirectory(walk.path, &directory);
    if (error != 0)
    {
        Fail(walk, "read", walk.path, error);
        return;
    }
    for (;;)
    {
        const char* name = nullptr;
        error = walk.system.NextName(directory, &name);
        walk.path[length] = '\0';
        if (error != 0)
        {
            Fail(walk, "read", walk.path, error);
            break;
        }
        if (name == nullptr)
        {
            break;
        }
        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
        {
            continue;
        }
        if (++walk.entries > MigrationMaximumEntries)
        {
            if (walk.entries == MigrationMaximumEntries + 1)
            {
                Fail(walk, "walk all of", walk.path, E2BIG);
            }
            break;
        }
        if (name[0] == '\0' || strchr(name, '/') != nullptr)
        {
            Leave(walk, walk.path, "holds a name that is not one", Area::System);
            continue;
        }
        each(name);
    }
    walk.path[length] = '\0';
    walk.system.CloseDirectory(directory);
}

void WalkEntries(Walk& walk, size_t length, unsigned depth, Area area)
{
    ForEachName(walk, length,
                [&](const char* name)
                {
                    if (!Append(walk, length, name))
                    {
                        Leave(walk, walk.path, "holds a path too long to walk", area);
                        return;
                    }
                    NodeInfo info{};
                    const int error = walk.system.Look(walk.path, &info);
                    if (error != 0)
                    {
                        Fail(walk, "look at", walk.path, error);
                        return;
                    }
                    if (info.device != walk.device || !Handle(walk, info, area))
                    {
                        return;
                    }
                    if (depth >= MigrationMaximumDepth)
                    {
                        Leave(walk, walk.path, "too deep to walk", area);
                        return;
                    }
                    WalkEntries(walk, strlen(walk.path), depth + 1, area);
                });
}

// Puts path in walk.path and looks at it. False when it is missing, on another volume, or cannot
// be looked at, the last of which is a failure.
bool At(Walk& walk, const char* path, NodeInfo* info, bool* missing = nullptr)
{
    snprintf(walk.path, sizeof(walk.path), "%s", path);
    const int error = walk.system.Look(walk.path, info);
    if (missing != nullptr)
    {
        *missing = error == ENOENT;
    }
    if (error != 0)
    {
        if (error != ENOENT)
        {
            Fail(walk, "look at", walk.path, error);
        }
        return false;
    }
    return info->device == walk.device;
}

bool IsRealDirectory(Walk& walk, const char* path)
{
    NodeInfo info{};
    return At(walk, path, &info) && S_ISDIR(info.mode);
}

void TopDirectories(Walk& walk)
{
    NodeInfo info{};
    if (!At(walk, "/", &info))
    {
        return;
    }
    Handle(walk, info, Area::System);
    ForEachName(walk, 1,
                [&](const char* name)
                {
                    for (const char* other : NotTopDirectories)
                    {
                        if (strcmp(name, other) == 0)
                        {
                            return;
                        }
                    }
                    if (!Append(walk, 1, name))
                    {
                        return;
                    }
                    NodeInfo entry{};
                    const int error = walk.system.Look(walk.path, &entry);
                    if (error != 0)
                    {
                        Fail(walk, "look at", walk.path, error);
                    }
                    else if (entry.device == walk.device && S_ISDIR(entry.mode))
                    {
                        Handle(walk, entry, Area::System);
                    }
                });
}

void MakeFeatherHome(Walk& walk)
{
    if (walk.list)
    {
        Print(walk, "init: create %s", FeatherHome);
    }
    if (!walk.apply)
    {
        return;
    }
    int error = walk.system.MakeDirectory(FeatherHome, HomeMode);
    if (error == 0)
    {
        // A stop before this leaves a uid 0 directory, which the walk of /home gives away.
        error = walk.system.SetOwner(FeatherHome, HomeUser, HomeUser);
    }
    if (error != 0)
    {
        Fail(walk, "create", FeatherHome, error);
    }
}

void Homes(Walk& walk)
{
    NodeInfo info{};
    bool missing = false;
    // A root without /home gets none: init then keeps HOME=/.
    if (!At(walk, HomeDirectory, &info, &missing))
    {
        return;
    }
    if (!S_ISDIR(info.mode))
    {
        Leave(walk, HomeDirectory, "not a directory, there are no homes in it", Area::System);
        return;
    }
    WalkEntries(walk, sizeof(HomeDirectory) - 1, 1, Area::Home);
    if (!At(walk, FeatherHome, &info, &missing) && missing)
    {
        MakeFeatherHome(walk);
    }
}

// Before the trees, so that a removal does not shift a directory being read.
void PrivilegedNames(Walk& walk)
{
    for (const char* path : PrivilegedPaths)
    {
        const char* parent = path[1] == 's' ? "/sbin" : "/bin";
        NodeInfo info{};
        if (!IsRealDirectory(walk, parent) || !At(walk, path, &info) || S_ISDIR(info.mode))
        {
            continue;
        }
        if (walk.list)
        {
            Print(walk, "init: found %s, which would be run instead of /system's", path);
        }
        if (!MustRemove(path, info))
        {
            continue;
        }
        if (ShowChange(walk, Area::System))
        {
            Print(walk, "init: remove %s: it is a link or has other names", path);
        }
        if (walk.apply)
        {
            const int error = walk.system.Remove(path);
            if (error != 0)
            {
                Fail(walk, "remove", path, error);
            }
        }
    }
}

void Trees(Walk& walk)
{
    for (const char* tree : SystemTrees)
    {
        NodeInfo info{};
        if (At(walk, tree, &info) && Handle(walk, info, Area::System))
        {
            WalkEntries(walk, strlen(tree), 1, Area::System);
        }
    }
}

void Pass(Walk& walk, bool apply, bool list)
{
    walk.apply = apply;
    walk.list = list;
    walk.changes = 0;
    walk.failures = 0;
    walk.left = 0;
    walk.entries = 0;
    walk.shown_home = 0;
    walk.hidden = 0;
    TopDirectories(walk);
    Homes(walk);
    PrivilegedNames(walk);
    Trees(walk);
    if (list && (walk.changes != 0 || walk.left != 0))
    {
        Print(walk, "init: %u to change, %u left as they are, %u of these lines not shown",
              walk.changes, walk.left, walk.hidden);
    }
}

} // namespace

Decision DecideSystem(const NodeInfo& info, bool privileged_name)
{
    Decision decision{};
    decision.group = KeepOwner;
    uint32_t mode = info.mode & PermissionBits;
    if (info.user != 0)
    {
        decision.set_owner = true;
        decision.user = 0;
        // As the kernel does it: a regular file given away loses its set-id bits, so none of them
        // ever becomes uid 0's here.
        if (S_ISREG(info.mode))
        {
            mode &= ~SetIdMask;
        }
    }
    decision.mode = mode;
    if (S_ISLNK(info.mode))
    {
        decision.left = Left::Link;
        return decision;
    }
    decision.mode = mode & ~022U;
    if (privileged_name && !S_ISDIR(info.mode))
    {
        decision.mode &= ~0111U;
    }
    decision.set_mode = decision.mode != mode;
    decision.descend = S_ISDIR(info.mode);
    if (!S_ISDIR(info.mode) && (decision.mode & SetIdMask) != 0)
    {
        decision.left = Left::SetIdBits;
    }
    return decision;
}

Decision DecideHome(const NodeInfo& info)
{
    Decision decision{};
    decision.mode = info.mode & PermissionBits;
    const bool old = info.user == 0 && info.group == 0;
    if (S_ISDIR(info.mode))
    {
        decision.descend = info.user == 0 || info.user == HomeUser;
        if (!decision.descend)
        {
            decision.left = Left::OtherOwner;
        }
    }
    else if (old && info.links > 1)
    {
        decision.left = Left::HardLinked;
        return decision;
    }
    if (old)
    {
        decision.set_owner = true;
        decision.user = HomeUser;
        decision.group = HomeUser;
        if (S_ISREG(info.mode))
        {
            decision.mode &= ~SetIdMask;
        }
    }
    return decision;
}

Migration RunMigration(MigrationSystem& system)
{
    char version[16];
    size_t length = 0;
    int error = system.ReadVersion(version, sizeof(version) - 1, &length);
    if (error == ENOENT)
    {
        return Migration::NotNeeded;
    }
    if (error != 0 || length >= sizeof(version))
    {
        system.Print("init: cannot read security-version; the disk is not changed");
        return Migration::Failed;
    }
    version[length] = '\0';
    if (strcmp(version, MigratedSecurityVersion) == 0)
    {
        return Migration::NotNeeded;
    }
    const bool listed = strcmp(version, ListedSecurityVersion) == 0;
    if (!listed && strcmp(version, PendingSecurityVersion) != 0)
    {
        system.Print("init: unknown security-version; the disk is not changed");
        return Migration::NotNeeded;
    }

    error = system.SetOwner("/", KeepOwner, KeepOwner);
    if (error == EROFS)
    {
        system.Print("init: / is read-only; its owners and modes stay");
        return Migration::ReadOnly;
    }
    // A volume that stores no owners (EPERM) has nothing to tighten.
    if (error == EPERM)
    {
        return system.WriteVersion(MigratedSecurityVersion) == 0 ? Migration::Done
                                                                 : Migration::Failed;
    }
    NodeInfo root{};
    if (error == 0)
    {
        error = system.Look("/", &root);
    }
    if (error != 0)
    {
        system.Print("init: cannot look at /; the disk is not changed");
        return Migration::Failed;
    }

    Walk walk = {.system = system,
                 .apply = false,
                 .list = false,
                 .device = root.device,
                 .changes = 0,
                 .failures = 0,
                 .left = 0,
                 .entries = 0,
                 .shown_home = 0,
                 .hidden = 0,
                 .announced = false,
                 .path = {}};
    if (listed)
    {
        Pass(walk, true, true);
    }
    else
    {
        Pass(walk, false, true);
        // Only a change to what is there waits for the key.
        if (walk.changes != 0)
        {
            if (system.WriteVersion(ListedSecurityVersion) != 0)
            {
                system.Print("init: cannot write security-version; the disk is not changed");
                return Migration::Failed;
            }
            if (!system.WaitForKey("init: press a key to apply this now; without one the next "
                                   "boot applies it"))
            {
                system.Print("init: not applied; the next boot applies it");
                return Migration::Deferred;
            }
        }
        Pass(walk, true, false);
    }
    if (walk.failures != 0 || system.WriteVersion(MigratedSecurityVersion) != 0)
    {
        system.Print("init: the disk is not all changed; the next boot tries again");
        return Migration::Failed;
    }
    if (walk.announced)
    {
        system.Print("init: the disk's owners and modes are done");
    }
    return Migration::Done;
}

} // namespace FeatherOS::User::Auth
