#ifndef FEATHEROS_LIBC_UNISTD_H
#define FEATHEROS_LIBC_UNISTD_H

#include <stddef.h>
#include <stdint.h>
#include <sys/cdefs.h>
#include <sys/types.h>

// All three are the console: reading returns one line at a time, and only the foreground
// program may read.
#define STDIN_FILENO 0
#define STDOUT_FILENO 1
#define STDERR_FILENO 2

#ifndef SEEK_SET
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2
#endif

// CLOCK_REALTIME and CLOCK_MONOTONIC work with clock_gettime, and clock_getres.
#define _POSIX_TIMERS 200809L
#define _POSIX_MONOTONIC_CLOCK 200809L

// sysconf names, with Linux's values.
#define _SC_OPEN_MAX 4
#define _SC_PAGESIZE 30
#define _SC_PAGE_SIZE _SC_PAGESIZE
#define _SC_NPROCESSORS_CONF 83
#define _SC_NPROCESSORS_ONLN 84
#define _SC_ARG_MAX 0
#define _SC_GETPW_R_SIZE_MAX 70

// access modes, the kernel's AccessRead, AccessWrite and AccessExecute.
#define F_OK 0
#define X_OK 1
#define W_OK 2
#define R_OK 4

__BEGIN_DECLS

extern char** environ;

ssize_t read(int descriptor, void* buffer, size_t count);
ssize_t write(int descriptor, const void* buffer, size_t count);
int close(int descriptor);
// descriptors[0] gets the read end and descriptors[1] the write end. A pipe holds 4 KiB; writes
// of up to PIPE_BUF bytes are never split. Reading returns 0 once every write end is closed,
// and writing fails with EPIPE once every read end is.
int pipe(int descriptors[2]);
// flags may hold O_CLOEXEC.
int pipe2(int descriptors[2], int flags);
// Copies share the file's offset, and are not close-on-exec.
int dup(int descriptor);
int dup2(int descriptor, int target);
// dup2, but EINVAL when both are the same; flags may hold O_CLOEXEC.
int dup3(int descriptor, int target, int flags);
// Offsets past the end of the file fail with EINVAL.
off_t lseek(int descriptor, off_t offset, int whence);
// Seek, transfer and seek back: not atomic against other users of the same open file; ESPIPE on a
// pipe or terminal.
ssize_t pread(int descriptor, void* buffer, size_t count, off_t offset);
ssize_t pwrite(int descriptor, const void* buffer, size_t count, off_t offset);
// Only for a memory object (memfd_create), whose size can be set once: length is rounded up to
// pages, 0 leaves it empty, and a second call with another size is EINVAL. EFBIG above 256 MiB,
// ENOMEM past the process's page limit or the system's share for such objects. Any other
// descriptor, and a negative length, give EINVAL.
int ftruncate(int descriptor, off_t length);
// Removes a symbolic link itself, not what it points to.
int unlink(const char* path);
int rmdir(const char* path);
void sync(void);
// Both flush every filesystem, as sync does, after checking that descriptor is open (EBADF).
int fsync(int descriptor);
int fdatasync(int descriptor);
// The target of a symbolic link, cut to size bytes without a terminator; EINVAL for anything else.
ssize_t readlink(const char* path, char* buffer, size_t size);
// target is stored as given and need not exist. EPERM where the filesystem cannot hold links
// (FAT16, the virtual filesystems), EROFS on a read-only one, such as the ext2 mount so far.
int symlink(const char* target, const char* path);
// Neither name is followed. EXDEV across filesystems; EPERM for a directory or where the
// filesystem cannot hold hard links, which no writable one can yet.
int link(const char* from, const char* to);
// The *at forms take AT_FDCWD or an absolute path, as openat does. linkat's flags may hold
// AT_SYMLINK_FOLLOW.
ssize_t readlinkat(int directory, const char* path, char* buffer, size_t size);
int symlinkat(const char* target, int directory, const char* path);
int linkat(int from_directory, const char* from, int to_directory, const char* to, int flags);
// An id of (uid_t)-1 or (gid_t)-1 keeps that half. chown follows a symbolic link, lchown changes
// the link itself. EPERM unless the caller is uid 0, or owns the file and keeps its owner and
// names a group it is in; a change of owner clears the set-id bits.
int chown(const char* path, uid_t user, gid_t group);
int lchown(const char* path, uid_t user, gid_t group);
// Not supported: the kernel changes an owner by path only. EBADF for a bad descriptor, else ENOSYS.
int fchown(int descriptor, uid_t user, gid_t group);
// chown from the working directory (AT_FDCWD) or by an absolute path; flags may hold
// AT_SYMLINK_NOFOLLOW, which makes it lchown.
int fchownat(int directory, const char* path, uid_t user, gid_t group, int flags);
int chdir(const char* path);
char* getcwd(char* buffer, size_t size);
int access(const char* path, int mode);
int isatty(int descriptor);
// Both end early, failing with EINTR or returning the seconds left, when a signal arrives.
unsigned int sleep(unsigned int seconds);
int usleep(unsigned int microseconds);
// Moves the end of the heap that malloc also uses, and returns the old end. A negative increment
// returns the whole pages above the new end to the kernel; going below the heap's start fails
// with EINVAL. While a program's own sbrk memory lies above malloc's, malloc cannot shrink.
void* sbrk(intptr_t increment);
pid_t getpid(void);
pid_t getppid(void);
pid_t getpgrp(void);
// Fails with ESRCH for a process that does not exist; groups of other sessions are visible too.
pid_t getpgid(pid_t pid);
// The group that may read the caller's controlling terminal; ENOTTY on any other terminal. Its
// session leader or a member of the foreground group may change it, others get EIO, and only to a
// group of the session, otherwise EPERM.
pid_t tcgetpgrp(int descriptor);
int tcsetpgrp(int descriptor, pid_t group);
// Starts a session without a controlling terminal, led by the caller; EPERM for a group leader.
pid_t setsid(void);
// Fails with ESRCH for a process that does not exist.
pid_t getsid(pid_t pid);

// The real and the effective ids, as the kernel keeps them per process (docs/design/security.md).
// Every process starts with the ids of its parent, init with 0, until a program with the Identity
// right changes them.
uid_t getuid(void);
uid_t geteuid(void);
gid_t getgid(void);
gid_t getegid(void);
// The supplementary groups only, at most four. size 0 returns their number and stores nothing;
// EINVAL when size is smaller than the number.
int getgroups(int size, gid_t* list);
// The saved ids too.
int getresuid(uid_t* real, uid_t* effective, uid_t* saved);
int getresgid(gid_t* real, gid_t* effective, gid_t* saved);
// "root" for a process whose real uid is 0, else NULL with ENXIO: there are no accounts to name
// anyone else yet.
char* getlogin(void);
// POSIX's setuid: with effective uid 0 and the Identity right all three ids become uid, else only
// the effective one changes, and only to the real or the saved one; EPERM otherwise. The kernel
// decides in one step, so a thread that changes the ids meanwhile cannot make it set more. A uid
// of (uid_t)-1 is EINVAL. setgid is the same for the groups.
int setuid(uid_t uid);
int setgid(gid_t gid);
// Only the effective id, to the real, the effective or the saved one (any with uid 0 and Identity).
int seteuid(uid_t uid);
int setegid(gid_t gid);
// The kernel's own call: each id may be (uid_t)-1 to keep it; the rule of the kernel's SetUserIds
// (a rearrangement of the process's own ids, or any with uid 0 and Identity). setreuid, setregid,
// setgroups and initgroups are not provided: a spawner sets groups with
// posix_spawnattr_setcredentials_np.
int setresuid(uid_t real, uid_t effective, uid_t saved);
int setresgid(gid_t real, gid_t effective, gid_t saved);
// Nonzero for a process started through a set-id program, and for what it started with a plain
// spawn: it may hold more than its caller's authority.
int issetugid(void);
__attribute__((__noreturn__)) void _exit(int status);
// Waits for a signal; returns -1 with EINTR once its handler has run.
int pause(void);
// The CPU counts come from /proc/stat; other names fail with EINVAL.
long sysconf(int name);
// "featheros"; ENAMETOOLONG when it does not fit with its terminator. The name cannot be changed:
// sethostname fails with ENOSYS.
int gethostname(char* name, size_t size);
int sethostname(const char* name, size_t size);
// Programs start only through posix_spawn: these fail with ENOSYS.
pid_t fork(void);
int execve(const char* path, char* const arguments[], char* const environment[]);
int execv(const char* path, char* const arguments[]);
int execvp(const char* file, char* const arguments[]);
// execl, execlp and execle gather their arguments up to a null pointer and call execv, execvp and
// execve: ENOSYS as they are.
int execl(const char* path, const char* argument, ...);
int execlp(const char* file, const char* argument, ...);
int execle(const char* path, const char* argument, ...);
// 4096.
int getpagesize(void);
// Prompts on /dev/tty (standard input when that fails) and reads a line without turning echo off,
// or with echo off when the terminal allows it; the result is in a static buffer.
char* getpass(const char* prompt);
// No timer delivers SIGALRM: alarm schedules nothing and returns 0.
unsigned int alarm(unsigned int seconds);

// getopt scans argv for single-letter options; options lists them, a letter followed by ':'
// takes an argument (optarg), and a leading ':' makes a missing argument return ':' and keeps
// getopt quiet. Setting optind to 0 starts a new scan. No GNU permutation: scanning stops at the
// first operand.
extern char* optarg;
extern int optind;
extern int opterr;
extern int optopt;
int getopt(int argc, char* const argv[], const char* options);

__END_DECLS

#endif
