#ifndef FEATHEROS_LIBC_FCNTL_H
#define FEATHEROS_LIBC_FCNTL_H

#include <sys/cdefs.h>
#include <sys/types.h>

// The values match Linux.
#define O_RDONLY 00
#define O_WRONLY 01
#define O_RDWR 02
#define O_ACCMODE 03
#define O_CREAT 0100
#define O_EXCL 0200
#define O_TRUNC 01000
#define O_APPEND 02000
// A session leader without a controlling terminal takes the first terminal it opens, unless it
// passes this.
#define O_NOCTTY 0400
// Calls that would wait fail with EAGAIN instead, or a socket's connect with EINPROGRESS. Every
// descriptor that shares the open file, through dup or posix_spawn, shares this flag.
#define O_NONBLOCK 04000
#define O_NDELAY O_NONBLOCK
// The descriptor is not passed to programs this one starts.
#define O_CLOEXEC 02000000
// A symbolic link in the last component fails with ELOOP instead of being followed. Linux's
// generic value; its x86-64 value differs from its AArch64 one, and FeatherOS uses one for both.
#define O_NOFOLLOW 0400000

// fcntl commands, as on Linux. F_SETFL changes O_APPEND and O_NONBLOCK, except on terminals,
// and ignores other flags. Record locks are not kept: F_SETLK and F_SETLKW succeed on an open
// descriptor without locking anything, and F_GETLK reports F_UNLCK.
#define F_DUPFD 0
#define F_GETFD 1
#define F_SETFD 2
#define F_GETFL 3
#define F_SETFL 4
#define F_GETLK 5
#define F_SETLK 6
#define F_SETLKW 7
#define F_DUPFD_CLOEXEC 1030
#define FD_CLOEXEC 1

#define F_RDLCK 0
#define F_WRLCK 1
#define F_UNLCK 2

struct flock
{
    short l_type;
    short l_whence;
    off_t l_start;
    off_t l_len;
    pid_t l_pid;
};

// openat's directory for paths relative to the working directory.
#define AT_FDCWD (-100)
// The *at functions' flags, as on Linux: fstatat-style calls that describe a link itself, and
// linkat following a link in its source.
#define AT_SYMLINK_NOFOLLOW 0x100
#define AT_SYMLINK_FOLLOW 0x400

__BEGIN_DECLS

// O_CREAT and O_TRUNC need write access. With O_CREAT the mode argument is required: a new file
// gets its permission bits (07777) less the file mask, of which only 0777 are kept (a set-ID bit
// is dropped). Without O_CREAT no mode is read. O_CREAT | O_EXCL fails with EEXIST for any name
// that exists, a dangling symbolic link too; O_EXCL without O_CREAT does nothing.
int open(const char* path, int flags, ...);
// Directories cannot be opened, so a relative path works only with AT_FDCWD.
int openat(int directory, const char* path, int flags, ...);
int creat(const char* path, mode_t mode);
int fcntl(int descriptor, int command, ...);

__END_DECLS

#endif
