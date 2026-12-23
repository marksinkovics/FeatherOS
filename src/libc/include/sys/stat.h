#ifndef FEATHEROS_LIBC_SYS_STAT_H
#define FEATHEROS_LIBC_SYS_STAT_H

#include <sys/cdefs.h>
#include <sys/types.h>
#include <time.h>

#define S_IFMT 0170000
#define S_IFSOCK 0140000
#define S_IFLNK 0120000
#define S_IFREG 0100000
#define S_IFBLK 0060000
#define S_IFDIR 0040000
#define S_IFCHR 0020000
#define S_IFIFO 0010000
#define S_ISREG(mode) (((mode) & S_IFMT) == S_IFREG)
#define S_ISDIR(mode) (((mode) & S_IFMT) == S_IFDIR)
#define S_ISCHR(mode) (((mode) & S_IFMT) == S_IFCHR)
#define S_ISBLK(mode) (((mode) & S_IFMT) == S_IFBLK)
#define S_ISFIFO(mode) (((mode) & S_IFMT) == S_IFIFO)
#define S_ISLNK(mode) (((mode) & S_IFMT) == S_IFLNK)
#define S_ISSOCK(mode) (((mode) & S_IFMT) == S_IFSOCK)

#define S_ISUID 04000
#define S_ISGID 02000
#define S_ISVTX 01000
#define S_IRWXU 0700
#define S_IRUSR 0400
#define S_IWUSR 0200
#define S_IXUSR 0100
#define S_IRWXG 0070
#define S_IRGRP 0040
#define S_IWGRP 0020
#define S_IXGRP 0010
#define S_IRWXO 0007
#define S_IROTH 0004
#define S_IWOTH 0002
#define S_IXOTH 0001

// Modes, owners, link counts and times are what the filesystem stores: ext2 has them all, FAT16
// only 0644 or 0755 (0444 or 0555 read-only) and no times, and the virtual filesystems fixed
// modes. Owners and permissions are not enforced yet. st_dev is a number per mount.
struct stat
{
    dev_t st_dev;
    ino_t st_ino;
    mode_t st_mode;
    nlink_t st_nlink;
    uid_t st_uid;
    gid_t st_gid;
    dev_t st_rdev;
    off_t st_size;
    blksize_t st_blksize;
    blkcnt_t st_blocks;
    struct timespec st_atim;
    struct timespec st_mtim;
    struct timespec st_ctim;
};

#define st_atime st_atim.tv_sec
#define st_mtime st_mtim.tv_sec
#define st_ctime st_ctim.tv_sec

__BEGIN_DECLS

// stat follows a symbolic link in the last component; lstat describes the link itself.
int stat(const char* path, struct stat* status);
int lstat(const char* path, struct stat* status);
int fstat(int descriptor, struct stat* status);
// The mode is cut to 0777 and by the file mask (umask) on a filesystem that stores modes; FAT16 and
// the virtual filesystems keep their fixed ones.
int mkdir(const char* path, mode_t mode);
// Follows a symbolic link. The permission bits of mode are 07777: the type bits are ignored. EPERM
// unless the caller is uid 0 or owns the file, and for a set-group-ID bit on a file whose group
// the caller is not in; EBUSY for a set-ID bit added to a file open for writing; EPERM on FAT16 and
// the virtual filesystems, EROFS on a read-only one.
int chmod(const char* path, mode_t mode);
// chmod on the open file's node; EBADF for a bad descriptor.
int fchmod(int descriptor, mode_t mode);
// chmod from the working directory (AT_FDCWD) or by an absolute path; AT_SYMLINK_NOFOLLOW gives
// ENOTSUP.
int fchmodat(int directory, const char* path, mode_t mode, int flags);
// For utimensat and futimens' times: the current time, or leave the time as it is.
#define UTIME_NOW 0x3fffffff
#define UTIME_OMIT 0x3ffffffe
// times is two timespecs (access, modification) or null for both UTIME_NOW. The owner and uid 0 set
// any time; anyone else with write access only UTIME_NOW or UTIME_OMIT (EACCES without write
// access, EPERM for another value). EINVAL for tv_nsec past 999999999 that is not UTIME_*, EROFS on
// a read-only mount, EPERM on FAT16 and the virtual filesystems, which store no times; the
// status-change time becomes the present time. Relative paths only from AT_FDCWD or as absolute
// ones; flags may hold AT_SYMLINK_NOFOLLOW.
int utimensat(int directory, const char* path, const struct timespec times[2], int flags);
int futimens(int descriptor, const struct timespec times[2]);
// Sets the file mask (mask & 0777) that open, creat and mkdir clear from the modes they are given,
// and returns the previous one. It starts at 022 and a spawned program inherits it.
mode_t umask(mode_t mask);

__END_DECLS

#endif
