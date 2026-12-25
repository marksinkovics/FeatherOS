#ifndef FEATHEROS_LIBC_SYS_TYPES_H
#define FEATHEROS_LIBC_SYS_TYPES_H

#include <stddef.h>

typedef long ssize_t;
typedef long off_t;
typedef int pid_t;
typedef unsigned int mode_t;
typedef unsigned long ino_t;
typedef unsigned long dev_t;
typedef unsigned long nlink_t;
typedef unsigned int uid_t;
typedef unsigned int gid_t;
typedef long blksize_t;
typedef long blkcnt_t;
typedef unsigned long fsblkcnt_t;
typedef unsigned long fsfilcnt_t;
typedef long time_t;
typedef long suseconds_t;

// glibc defines these here (through sys/select.h), so sys/types.h alone gives select and fd_set.
struct timeval
{
    time_t tv_sec;
    suseconds_t tv_usec;
};

struct timespec
{
    time_t tv_sec;
    long tv_nsec;
};

typedef unsigned long sigset_t;

#include <sys/select.h>

#endif
