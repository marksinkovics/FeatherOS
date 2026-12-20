#ifndef FEATHEROS_LIBC_SYS_STATVFS_H
#define FEATHEROS_LIBC_SYS_STATVFS_H

#include <sys/cdefs.h>
#include <sys/types.h>

__BEGIN_DECLS

#define ST_RDONLY 1

struct statvfs
{
    unsigned long f_bsize;
    unsigned long f_frsize;
    fsblkcnt_t f_blocks;
    fsblkcnt_t f_bfree;
    fsblkcnt_t f_bavail;
    fsfilcnt_t f_files;
    fsfilcnt_t f_ffree;
    fsfilcnt_t f_favail;
    unsigned long f_fsid;
    unsigned long f_flag;
    unsigned long f_namemax;
};

// Reads /proc/fsstat for the mount that holds the resolved path, so ENOENT and the other
// realpath errors apply; EIO if the file cannot be read or lists no mount for it. A mount with no
// space counts (/system, /dev, /proc) reports zero blocks and nodes. f_bavail equals f_bfree,
// f_fsid is 0 and f_namemax is 255; ST_RDONLY is the only f_flag.
int statvfs(const char* path, struct statvfs* buffer);
// Not supported: a descriptor has no path. EBADF for a bad descriptor, else ENOSYS.
int fstatvfs(int descriptor, struct statvfs* buffer);

__END_DECLS

#endif
