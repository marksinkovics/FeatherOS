#include "libc/spawn_request.h"
#include "libc/syscall_result.h"
#include "user/process.h"
#include "user/syscall.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <spawn.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static_assert(ARG_MAX == FeatherOS::User::MaximumCommandLineLength,
              "ARG_MAX is the spawn command line limit");

namespace
{

constexpr int SignalSegmentationFault = 11;
constexpr uint64_t PollMilliseconds = 10;
// posix_spawnp's search list when PATH is not set.
constexpr char DefaultSearchPath[] = "/bin:/sbin:/system";
// The most children the kernel lets a process have (ResourceChildren's ceiling, which only a holder
// of Identity can reach), so every child that can be alive is tracked.
constexpr size_t MaximumChildren = FeatherOS::User::MaximumChildLimit;
// What the _np setters select in posix_spawnattr_t::selected.
constexpr unsigned SelectedCredentials = 1;
constexpr unsigned SelectedRights = 2;
constexpr unsigned SelectedDirectory = 4;
constexpr unsigned SelectedDescriptors = 8;
constexpr unsigned SelectedView = 16;
constexpr unsigned SelectedPageLimit = 32;

enum FileActionKind
{
    ActionDuplicate,
    ActionOpen,
    ActionClose,
};
// Copies of the caller's descriptors that file actions replace sit at or above this one, out
// of the way of the low numbers the actions usually name.
constexpr int SavedDescriptorBase = 24;

struct SavedDescriptor
{
    int descriptor;
    // -1 if the descriptor was closed.
    int copy;
    // dup2 makes a descriptor that is not close-on-exec, so the flag is put back by hand: a
    // restored descriptor that lost it would leak into the caller's next child.
    bool close_on_exec;
};

// Keeps the first state of each descriptor the actions touch, so it can be put back.
struct SavedDescriptors
{
    SavedDescriptor entries[POSIX_SPAWN_MAXIMUM_FILE_ACTIONS];
    int count = 0;

    bool Save(int descriptor)
    {
        for (int index = 0; index < count; ++index)
        {
            if (entries[index].descriptor == descriptor)
            {
                return true;
            }
        }
        const int copy = fcntl(descriptor, F_DUPFD_CLOEXEC, SavedDescriptorBase);
        if (copy < 0 && errno != EBADF)
        {
            return false;
        }
        const int flags = copy >= 0 ? fcntl(descriptor, F_GETFD) : 0;
        entries[count++] = {descriptor, copy, flags > 0 && (flags & FD_CLOEXEC) != 0};
        return true;
    }

    void Restore()
    {
        const int error = errno;
        for (int index = count - 1; index >= 0; --index)
        {
            const SavedDescriptor& saved = entries[index];
            if (saved.copy >= 0)
            {
                dup2(saved.copy, saved.descriptor);
                if (saved.close_on_exec)
                {
                    fcntl(saved.descriptor, F_SETFD, FD_CLOEXEC);
                }
                close(saved.copy);
            }
            else
            {
                close(saved.descriptor);
            }
        }
        count = 0;
        errno = error;
    }
};

// Returns 0 or an errno value; the caller restores the saved descriptors either way.
int ApplyFileActions(const posix_spawn_file_actions_t& file_actions, SavedDescriptors* saved)
{
    for (int index = 0; index < file_actions.count; ++index)
    {
        const __posix_spawn_file_action& action = file_actions.actions[index];
        if (!saved->Save(action.descriptor))
        {
            return errno;
        }
        if (action.kind == ActionDuplicate && dup2(action.source, action.descriptor) < 0)
        {
            return errno;
        }
        if (action.kind == ActionClose)
        {
            close(action.descriptor);
        }
        if (action.kind != ActionOpen)
        {
            continue;
        }
        // The open stands in for the child's, so it must not give this process a terminal.
        const int opened = open(action.path, (action.flags & ~O_CLOEXEC) | O_NOCTTY, action.mode);
        if (opened < 0)
        {
            return errno;
        }
        if (opened != action.descriptor)
        {
            const bool moved = dup2(opened, action.descriptor) >= 0;
            close(opened);
            if (!moved)
            {
                return errno;
            }
        }
    }
    return 0;
}

int AddFileAction(posix_spawn_file_actions_t* file_actions, const __posix_spawn_file_action& action)
{
    if (action.descriptor < 0 || action.source < 0)
    {
        return EBADF;
    }
    if (file_actions->count == POSIX_SPAWN_MAXIMUM_FILE_ACTIONS)
    {
        return ENOMEM;
    }
    file_actions->actions[file_actions->count++] = action;
    return 0;
}

// The children posix_spawn started and nobody has waited for yet, for waitpid(-1).
pid_t children[MaximumChildren];
size_t child_count = 0;

int ErrorFor(FeatherOS::LibC::SpawnRequestResult result)
{
    switch (result)
    {
    case FeatherOS::LibC::SpawnRequestResult::NotFound:
        return ENOENT;
    case FeatherOS::LibC::SpawnRequestResult::TooBig:
        return E2BIG;
    default:
        return EINVAL;
    }
}

void Forget(pid_t child)
{
    for (size_t index = 0; index < child_count; ++index)
    {
        if (children[index] == child)
        {
            children[index] = children[--child_count];
            return;
        }
    }
}

int EncodeStatus(uint64_t status)
{
    if (status == FeatherOS::User::ExitStatusFault ||
        status == FeatherOS::User::ExitStatusKernelAccessFault)
    {
        return SignalSegmentationFault;
    }
    if (FeatherOS::User::IsSignalExit(status))
    {
        return static_cast<int>(status - FeatherOS::User::ExitStatusSignalBase);
    }
    return static_cast<int>((status & 0xFF) << 8);
}

uint64_t WaitFlags(int options)
{
    return ((options & WNOHANG) != 0 ? FeatherOS::User::WaitNoHang : 0) |
           ((options & WUNTRACED) != 0 ? FeatherOS::User::WaitStopped : 0) |
           ((options & WCONTINUED) != 0 ? FeatherOS::User::WaitContinued : 0);
}

// 0 once the child is reaped, stopped or continued, 1 if it still runs and WNOHANG was set, or -1
// with errno.
int WaitFor(pid_t child, int* status, int options)
{
    uint64_t value = 0;
    const uint64_t result =
        FeatherOS::User::Wait(static_cast<uint64_t>(child), &value, WaitFlags(options));
    if (result == FeatherOS::User::SyscallErrorWouldBlock)
    {
        return 1;
    }
    if (FeatherOS::LibC::Check<int>(result) == -1)
    {
        return -1;
    }
    int encoded = 0;
    if (result == FeatherOS::User::WaitResultStopped)
    {
        encoded = static_cast<int>(((value & 0xFF) << 8) | 0x7F);
    }
    else if (result == FeatherOS::User::WaitResultContinued)
    {
        encoded = 0xFFFF;
    }
    else
    {
        Forget(child);
        encoded = EncodeStatus(value);
    }
    if (status != nullptr)
    {
        *status = encoded;
    }
    return 0;
}

// What the _np setters chose, as SpawnWith takes it; the Spawn flags are already in `flags`.
void BuildRequest(const posix_spawnattr_t& attributes, uint64_t flags,
                  FeatherOS::User::SpawnRequest* request,
                  FeatherOS::User::ViewEntry (&view)[FeatherOS::User::MaximumViewEntries])
{
    request->flags = flags;
    if ((attributes.selected & SelectedCredentials) != 0)
    {
        request->flags |= FeatherOS::User::SpawnSetIdentity;
        request->user = attributes.user;
        request->group = attributes.group;
        request->group_count = attributes.group_count;
        for (unsigned index = 0; index < attributes.group_count; ++index)
        {
            request->groups[index] = attributes.groups[index];
        }
        request->file_mask = attributes.file_mask;
    }
    if ((attributes.selected & SelectedRights) != 0)
    {
        request->flags |= FeatherOS::User::SpawnSetRights;
        request->rights = attributes.rights;
    }
    if ((attributes.selected & SelectedDescriptors) != 0)
    {
        request->flags |= FeatherOS::User::SpawnLimitDescriptors;
        request->descriptors = attributes.descriptors;
    }
    if ((attributes.selected & SelectedView) != 0)
    {
        for (unsigned index = 0; index < attributes.view_count; ++index)
        {
            view[index] = {reinterpret_cast<uint64_t>(attributes.view[index].path),
                           attributes.view[index].access, 0};
        }
        request->flags |= FeatherOS::User::SpawnSetView;
        request->view = reinterpret_cast<uint64_t>(view);
        request->view_count = attributes.view_count;
    }
    if ((attributes.selected & SelectedPageLimit) != 0)
    {
        request->page_limit = attributes.page_limit;
    }
    if ((attributes.selected & SelectedDirectory) != 0)
    {
        request->flags |= FeatherOS::User::SpawnSetDirectory;
        request->working_directory = reinterpret_cast<uint64_t>(attributes.directory);
    }
}

} // namespace

static int SpawnOnce(pid_t* pid, const char* path, const posix_spawn_file_actions_t* file_actions,
                     const posix_spawnattr_t* attributes, char* const argv[], char* const envp[])
{
    uint64_t flags = 0;
    FeatherOS::User::SpawnRequest request = {};
    if (attributes != nullptr)
    {
        flags |=
            (attributes->flags & POSIX_SPAWN_SETSID) != 0 ? FeatherOS::User::SpawnSessionLeader : 0;
        flags |= (attributes->flags & POSIX_SPAWN_BACKGROUND) != 0
                     ? FeatherOS::User::SpawnBackground
                     : 0;
        if ((attributes->flags & POSIX_SPAWN_SETPGROUP) != 0)
        {
            flags |=
                FeatherOS::User::SpawnSetGroup | (static_cast<uint64_t>(attributes->process_group)
                                                  << FeatherOS::User::SpawnGroupShift);
        }
    }
    char line[FeatherOS::User::MaximumCommandLineLength];
    char environment[FeatherOS::User::MaximumEnvironmentSize];
    FeatherOS::LibC::SpawnRequestResult built = FeatherOS::LibC::BuildCommandLine(path, argv, line);
    if (built == FeatherOS::LibC::SpawnRequestResult::Done)
    {
        built = FeatherOS::LibC::BuildEnvironmentBlock(envp, environment);
    }
    if (built != FeatherOS::LibC::SpawnRequestResult::Done)
    {
        return ErrorFor(built);
    }
    SavedDescriptors saved;
    if (file_actions != nullptr)
    {
        const int error = ApplyFileActions(*file_actions, &saved);
        if (error != 0)
        {
            saved.Restore();
            return error;
        }
    }
    uint64_t child;
    if (attributes != nullptr && attributes->selected != 0)
    {
        FeatherOS::User::ViewEntry view[FeatherOS::User::MaximumViewEntries] = {};
        BuildRequest(*attributes, flags, &request, view);
        child = FeatherOS::User::SpawnWith(line, &request, environment);
    }
    else
    {
        child = FeatherOS::User::Spawn(line, flags, environment);
    }
    saved.Restore();
    if (FeatherOS::User::IsSyscallError(child))
    {
        return FeatherOS::LibC::ErrorNumber(child);
    }
    if (child_count < MaximumChildren)
    {
        children[child_count++] = static_cast<pid_t>(child);
    }
    if (pid != nullptr)
    {
        *pid = static_cast<pid_t>(child);
    }
    return 0;
}

int posix_spawn(pid_t* pid, const char* path, const posix_spawn_file_actions_t* file_actions,
                const posix_spawnattr_t* attributes, char* const argv[], char* const envp[])
{
    int error = SpawnOnce(pid, path, file_actions, attributes, argv, envp);
    char system_path[PATH_MAX];
    if (error == ENOENT)
    {
        const char* name = nullptr;
        if (strncmp(path, "/bin/", 5) == 0)
        {
            name = path + 5;
        }
        else if (strncmp(path, "/usr/bin/", 9) == 0)
        {
            name = path + 9;
        }
        if (name != nullptr && *name != '\0' && strchr(name, '/') == nullptr &&
            strlen(name) + 9 < sizeof(system_path))
        {
            strcpy(system_path, "/system/");
            strcat(system_path, name);
            path = system_path;
            error = SpawnOnce(pid, path, file_actions, attributes, argv, envp);
        }
    }
    if (error != ENOEXEC)
    {
        return error;
    }
    const int file = open(path, O_RDONLY);
    if (file < 0)
    {
        return error;
    }
    char head[128];
    const ssize_t count = read(file, head, sizeof(head) - 1);
    close(file);
    if (count < 3 || head[0] != '#' || head[1] != '!')
    {
        return error;
    }
    head[count] = '\0';
    char* end = strchr(head, '\n');
    if (end != nullptr)
    {
        *end = '\0';
    }
    char* interpreter = head + 2;
    while (*interpreter == ' ' || *interpreter == '\t')
    {
        ++interpreter;
    }
    char* option = interpreter;
    while (*option != '\0' && *option != ' ' && *option != '\t')
    {
        ++option;
    }
    char* tail = nullptr;
    if (*option != '\0')
    {
        *option++ = '\0';
        while (*option == ' ' || *option == '\t')
        {
            ++option;
        }
        tail = option;
        char* stop = tail + strlen(tail);
        while (stop > tail && (stop[-1] == ' ' || stop[-1] == '\t' || stop[-1] == '\r'))
        {
            *--stop = '\0';
        }
        if (*tail == '\0')
        {
            tail = nullptr;
        }
    }
    if (*interpreter == '\0')
    {
        return error;
    }
    constexpr size_t MaximumArguments = 64;
    char* arguments[MaximumArguments];
    size_t used = 0;
    arguments[used++] = interpreter;
    if (tail != nullptr)
    {
        arguments[used++] = tail;
    }
    arguments[used++] = const_cast<char*>(path);
    for (size_t index = 1; argv != nullptr && argv[index] != nullptr; ++index)
    {
        if (used + 1 >= MaximumArguments)
        {
            return E2BIG;
        }
        arguments[used++] = argv[index];
    }
    arguments[used] = nullptr;
    return posix_spawn(pid, interpreter, file_actions, attributes, arguments, envp);
}

int posix_spawnp(pid_t* pid, const char* file, const posix_spawn_file_actions_t* file_actions,
                 const posix_spawnattr_t* attributes, char* const argv[], char* const envp[])
{
    if (*file == '\0' || strchr(file, '/') != nullptr)
    {
        return posix_spawn(pid, file, file_actions, attributes, argv, envp);
    }
    const char* search = getenv("PATH");
    if (search == nullptr)
    {
        search = DefaultSearchPath;
    }
    const int error = errno;
    char candidate[FeatherOS::User::MaximumPathLength];
    while (FeatherOS::LibC::NextSearchCandidate(&search, file, candidate))
    {
        struct stat status;
        if (stat(candidate, &status) == 0 && S_ISREG(status.st_mode))
        {
            errno = error;
            return posix_spawn(pid, candidate, file_actions, attributes, argv, envp);
        }
    }
    errno = error;
    return ENOENT;
}

int posix_spawn_file_actions_init(posix_spawn_file_actions_t* file_actions)
{
    file_actions->count = 0;
    return 0;
}

int posix_spawn_file_actions_adddup2(posix_spawn_file_actions_t* file_actions, int descriptor,
                                     int target)
{
    return AddFileAction(file_actions, {ActionDuplicate, target, descriptor, 0, 0, {}});
}

int posix_spawn_file_actions_addopen(posix_spawn_file_actions_t* file_actions, int descriptor,
                                     const char* path, int flags, mode_t mode)
{
    __posix_spawn_file_action action = {ActionOpen, descriptor, 0, flags, mode, {}};
    const size_t length = strlen(path);
    if (length >= sizeof(action.path))
    {
        return ENAMETOOLONG;
    }
    memcpy(action.path, path, length + 1);
    return AddFileAction(file_actions, action);
}

int posix_spawn_file_actions_addclose(posix_spawn_file_actions_t* file_actions, int descriptor)
{
    return AddFileAction(file_actions, {ActionClose, descriptor, 0, 0, 0, {}});
}

int posix_spawn_file_actions_destroy(posix_spawn_file_actions_t*)
{
    return 0;
}

int posix_spawnattr_init(posix_spawnattr_t* attributes)
{
    memset(attributes, 0, sizeof(*attributes));
    return 0;
}

int posix_spawnattr_destroy(posix_spawnattr_t*)
{
    return 0;
}

int posix_spawnattr_getflags(const posix_spawnattr_t* attributes, short* flags)
{
    *flags = attributes->flags;
    return 0;
}

int posix_spawnattr_setflags(posix_spawnattr_t* attributes, short flags)
{
    if ((flags & ~(POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_SETSID | POSIX_SPAWN_BACKGROUND)) != 0)
    {
        return EINVAL;
    }
    attributes->flags = flags;
    return 0;
}

int posix_spawnattr_getpgroup(const posix_spawnattr_t* attributes, pid_t* process_group)
{
    *process_group = attributes->process_group;
    return 0;
}

int posix_spawnattr_setpgroup(posix_spawnattr_t* attributes, pid_t process_group)
{
    if (process_group < 0)
    {
        return EINVAL;
    }
    attributes->process_group = process_group;
    return 0;
}

int posix_spawnattr_setcredentials_np(posix_spawnattr_t* attributes, uid_t user, gid_t group,
                                      const gid_t* groups, int group_count, mode_t file_mask)
{
    constexpr unsigned MaximumGroups = FeatherOS::User::MaximumGroups;
    constexpr unsigned KeepId = FeatherOS::User::KeepId;
    bool valid = group_count >= 0 && group_count <= static_cast<int>(MaximumGroups) &&
                 (group_count == 0 || groups != nullptr) && file_mask <= 0777 && user != KeepId &&
                 group != KeepId;
    for (int index = 0; valid && index < group_count; ++index)
    {
        valid = groups[index] != KeepId;
    }
    if (!valid)
    {
        return EINVAL;
    }
    attributes->selected |= SelectedCredentials;
    attributes->user = user;
    attributes->group = group;
    attributes->group_count = static_cast<unsigned>(group_count);
    memset(attributes->groups, 0, sizeof(attributes->groups));
    for (int index = 0; index < group_count; ++index)
    {
        attributes->groups[index] = groups[index];
    }
    attributes->file_mask = file_mask;
    return 0;
}

int posix_spawnattr_setrights_np(posix_spawnattr_t* attributes, unsigned long long rights)
{
    attributes->selected |= SelectedRights;
    attributes->rights = rights;
    return 0;
}

int posix_spawnattr_setdirectory_np(posix_spawnattr_t* attributes, const char* path)
{
    if (path == nullptr || *path == '\0')
    {
        return EINVAL;
    }
    const size_t length = strlen(path);
    if (length >= sizeof(attributes->directory))
    {
        return ENAMETOOLONG;
    }
    memcpy(attributes->directory, path, length + 1);
    attributes->selected |= SelectedDirectory;
    return 0;
}

int posix_spawnattr_setdescriptors_np(posix_spawnattr_t* attributes, int count)
{
    if (count < 0 || static_cast<uint64_t>(count) > FeatherOS::User::MaximumDescriptorLimit)
    {
        return EINVAL;
    }
    attributes->selected |= SelectedDescriptors;
    attributes->descriptors = static_cast<unsigned>(count);
    return 0;
}

int posix_spawnattr_setpagelimit_np(posix_spawnattr_t* attributes, size_t pages)
{
    if (pages > FeatherOS::User::MaximumPageLimit)
    {
        return EINVAL;
    }
    attributes->selected |= SelectedPageLimit;
    attributes->page_limit = static_cast<unsigned>(pages);
    return 0;
}

namespace
{

bool ValidViewEntry(const feather_view_entry& entry)
{
    constexpr unsigned Bits = FEATHER_VIEW_READ | FEATHER_VIEW_WRITE | FEATHER_VIEW_EXECUTE;
    const bool hide = entry.access == FEATHER_VIEW_HIDE;
    const bool given =
        (entry.access & Bits) != 0 && (entry.access & ~(Bits | FEATHER_VIEW_LIFT)) == 0;
    return entry.path != nullptr && entry.path[0] == '/' && (hide || given);
}

} // namespace

int posix_spawnattr_setview_np(posix_spawnattr_t* attributes, const feather_view_entry* view,
                               int count)
{
    if (view == nullptr || count < 1 || count > FEATHER_VIEW_MAXIMUM)
    {
        return EINVAL;
    }
    for (int index = 0; index < count; ++index)
    {
        if (!ValidViewEntry(view[index]))
        {
            return EINVAL;
        }
    }
    attributes->selected |= SelectedView;
    attributes->view = view;
    attributes->view_count = static_cast<unsigned>(count);
    return 0;
}

int feather_view_with_devices(const feather_view_entry* in, int count, feather_view_entry* out,
                              int capacity)
{
    static const feather_view_entry devices[] = {
        {"/dev/null", FEATHER_VIEW_READ | FEATHER_VIEW_WRITE},
        {"/dev/zero", FEATHER_VIEW_READ},
        {"/dev/random", FEATHER_VIEW_READ},
        {"/dev/tty", FEATHER_VIEW_READ | FEATHER_VIEW_WRITE},
    };
    constexpr int DeviceCount = sizeof(devices) / sizeof(devices[0]);
    if (count < 0 || (count > 0 && in == nullptr) || out == nullptr ||
        count + DeviceCount > FEATHER_VIEW_MAXIMUM || count + DeviceCount > capacity)
    {
        errno = EINVAL;
        return -1;
    }
    for (int index = 0; index < count; ++index)
    {
        if (!ValidViewEntry(in[index]))
        {
            errno = EINVAL;
            return -1;
        }
        out[index] = in[index];
    }
    for (int index = 0; index < DeviceCount; ++index)
    {
        out[count + index] = devices[index];
    }
    return count + DeviceCount;
}

pid_t waitpid(pid_t pid, int* status, int options)
{
    if ((options & ~(WNOHANG | WUNTRACED | WCONTINUED)) != 0)
    {
        errno = EINVAL;
        return -1;
    }
    const bool no_hang = (options & WNOHANG) != 0;
    if (pid > 0)
    {
        const int result = WaitFor(pid, status, options);
        return result == 0 ? pid : result == 1 ? 0 : -1;
    }
    // 0 means the caller's own group, and -n group n; -1 means any child.
    const pid_t group = pid == 0 ? getpgrp() : pid < -1 ? -pid : 0;
    for (;;)
    {
        bool any_child = false;
        for (size_t index = 0; index < child_count;)
        {
            const pid_t child = children[index];
            if (group != 0 && getpgid(child) != group)
            {
                ++index;
                continue;
            }
            any_child = true;
            const int result = WaitFor(child, status, options | WNOHANG);
            if (result == 0)
            {
                return child;
            }
            // A child that is gone is dropped; Forget moves the last one into its slot.
            if (result < 0)
            {
                Forget(child);
                continue;
            }
            ++index;
        }
        if (!any_child)
        {
            errno = ECHILD;
            return -1;
        }
        if (no_hang)
        {
            return 0;
        }
        FeatherOS::User::Sleep(PollMilliseconds);
    }
}

pid_t wait(int* status)
{
    return waitpid(-1, status, 0);
}
