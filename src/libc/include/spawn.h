#ifndef FEATHEROS_LIBC_SPAWN_H
#define FEATHEROS_LIBC_SPAWN_H

#include <featheros/security.h>
#include <limits.h>
#include <sys/cdefs.h>
#include <sys/types.h>

// glibc's values. POSIX_SPAWN_SETSID makes the child a session leader, which keeps the console
// and Ctrl+C from reaching past it. POSIX_SPAWN_SETPGROUP puts it in the attributes' process
// group: 0 for a new one it leads, or an existing group that is the caller's or holds one of its
// children. No other POSIX flags are supported.
#define POSIX_SPAWN_SETPGROUP 0x02
#define POSIX_SPAWN_SETSID 0x80
// FeatherOS: the child's group does not take the console. With POSIX_SPAWN_SETPGROUP for a new
// group, that makes a background job, whose console reads fail with EIO; in the caller's own
// group it changes nothing. Without it, the child's group becomes the foreground group, as if
// the caller had called tcsetpgrp.
#define POSIX_SPAWN_BACKGROUND 0x1000

#define POSIX_SPAWN_MAXIMUM_FILE_ACTIONS 8

// File actions run in order before the child starts, on descriptors it then inherits: the C
// library applies them to the caller's own descriptors around the Spawn syscall and puts those
// back afterwards, which is safe while programs have one thread.
struct __posix_spawn_file_action
{
    int kind;
    int descriptor;
    int source;
    int flags;
    mode_t mode;
    char path[PATH_MAX];
};

typedef struct
{
    int count;
    struct __posix_spawn_file_action actions[POSIX_SPAWN_MAXIMUM_FILE_ACTIONS];
} posix_spawn_file_actions_t;

// The fields after process_group are FeatherOS's (the _np setters below); use the functions, not
// the fields. A spawn whose attributes set none of them is a plain Spawn.
typedef struct
{
    short flags;
    pid_t process_group;
    unsigned int selected;
    uid_t user;
    gid_t group;
    unsigned int group_count;
    gid_t groups[4];
    mode_t file_mask;
    unsigned long long rights;
    unsigned int descriptors;
    const struct feather_view_entry* view;
    unsigned int view_count;
    unsigned int page_limit;
    char directory[PATH_MAX];
} posix_spawnattr_t;

__BEGIN_DECLS

// path is a program file, as "/bin/tool" or "./tool", or a name without a '/', which FeatherOS
// looks up in /system ("ls" is "/system/ls"). Any regular file may be tried: one that is not a
// program fails with ENOEXEC unless it starts with "#!" (then its interpreter runs it), one too
// large for a process's memory with ENOMEM, and a directory with EISDIR. Unless the attributes say
// otherwise, the child takes the console until it exits. argv[0] is replaced by path, or by the
// name for a program in /system. Returns 0 or an errno value.
int posix_spawn(pid_t* pid, const char* path, const posix_spawn_file_actions_t* file_actions,
                const posix_spawnattr_t* attributes, char* const argv[], char* const envp[]);
// Runs the first regular file named file in the directories of PATH ("/bin:/sbin:/system" when
// unset; empty entries are skipped), or file itself if it holds a '/'.
int posix_spawnp(pid_t* pid, const char* file, const posix_spawn_file_actions_t* file_actions,
                 const posix_spawnattr_t* attributes, char* const argv[], char* const envp[]);
int posix_spawn_file_actions_init(posix_spawn_file_actions_t* file_actions);
int posix_spawn_file_actions_destroy(posix_spawn_file_actions_t* file_actions);
// Each fails with ENOMEM past POSIX_SPAWN_MAXIMUM_FILE_ACTIONS, and addopen with ENAMETOOLONG
// for a path of PATH_MAX characters or more. addopen's mode is open's, applied with the caller's
// file mask when the action runs (in the caller, before the child starts); it needs O_CREAT.
int posix_spawn_file_actions_adddup2(posix_spawn_file_actions_t* file_actions, int descriptor,
                                     int target);
int posix_spawn_file_actions_addopen(posix_spawn_file_actions_t* file_actions, int descriptor,
                                     const char* path, int flags, mode_t mode);
int posix_spawn_file_actions_addclose(posix_spawn_file_actions_t* file_actions, int descriptor);
int posix_spawnattr_init(posix_spawnattr_t* attributes);
int posix_spawnattr_destroy(posix_spawnattr_t* attributes);
int posix_spawnattr_getflags(const posix_spawnattr_t* attributes, short* flags);
int posix_spawnattr_setflags(posix_spawnattr_t* attributes, short flags);
int posix_spawnattr_getpgroup(const posix_spawnattr_t* attributes, pid_t* process_group);
int posix_spawnattr_setpgroup(posix_spawnattr_t* attributes, pid_t process_group);

// FeatherOS extensions, for a caller that holds the right to ask (docs/design/security.md 4.1).
// The kernel decides; a refusal comes back from posix_spawn as EPERM (an identity or a right the
// caller may not give) or EINVAL.
// The child gets these user and group ids, all three of each, and the supplementary groups (at
// most 4), and the file creation mask (at most 0777). Needs the caller's Identity right unless the
// ids are its own. EINVAL for more than 4 groups, a mask above 0777 or an id of 0xFFFFFFFF.
int posix_spawnattr_setcredentials_np(posix_spawnattr_t* attributes, uid_t user, gid_t group,
                                      const gid_t* groups, int group_count, mode_t file_mask);
// The child's rights: a subset of the caller's, else EPERM from posix_spawn. 0 asks for none.
int posix_spawnattr_setrights_np(posix_spawnattr_t* attributes, unsigned long long rights);
// The child starts in this directory (a path, relative to the caller's working directory).
// ENAMETOOLONG for PATH_MAX characters or more, EINVAL for an empty path.
int posix_spawnattr_setdirectory_np(posix_spawnattr_t* attributes, const char* path);
// The child inherits only the descriptors numbered below count (3 for the standard ones), and
// that of those which are not close-on-exec. EINVAL for a count below 0 or above 1024.
int posix_spawnattr_setdescriptors_np(posix_spawnattr_t* attributes, int count);
// The child may have at most pages pages of memory (4 KiB each) instead of 16384; 0 is the default.
// More than the default needs the caller's Identity or Pages right, else EPERM from posix_spawn.
// EINVAL above 262144 (1 GiB). Not inherited by the child's own children.
int posix_spawnattr_setpagelimit_np(posix_spawnattr_t* attributes, size_t pages);

// The child can name only these paths (docs/design/security-S4.md). The array and its strings are
// kept, not copied: they must live until the spawn. EINVAL for a count of 0 or above 16, an access
// of 0 or with a bit other than read, write and execute, or a path that does not start with '/'.
// posix_spawn gives the kernel's error: ENOENT or EACCES for an entry the caller cannot name, EPERM
// for a view not within the caller's own.
int posix_spawnattr_setview_np(posix_spawnattr_t* attributes, const struct feather_view_entry* view,
                               int count);

__END_DECLS

#endif
