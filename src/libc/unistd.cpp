#include "libc/file_mode.h"
#include "libc/lock.h"
#include "libc/syscall_result.h"
#include "libc/vector_io.h"
#include "user/syscall.h"

#include <errno.h>
#include <fcntl.h>
#include <featheros.h>
#include <limits.h>
#include <stdarg.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/reboot.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <utime.h>
#include <sys/uio.h>
#include <time.h>
#include <unistd.h>

using FeatherOS::LibC::Check;

namespace
{

constexpr int KnownOpenFlags = O_ACCMODE | O_CREAT | O_EXCL | O_TRUNC | O_APPEND | O_CLOEXEC |
                               O_NONBLOCK | O_NOCTTY | O_NOFOLLOW;

// The *at functions take a relative path only from the working directory: directories cannot be
// opened, so no other descriptor names one. Sets errno and returns false otherwise.
bool FromWorkingDirectory(int directory, const char* path)
{
    if (path == nullptr)
    {
        errno = EFAULT;
        return false;
    }
    if (path[0] == '/' || directory == AT_FDCWD)
    {
        return true;
    }
    // fstat sets EBADF for a closed descriptor; an open one is never a directory.
    struct stat status;
    if (fstat(directory, &status) == 0)
    {
        errno = ENOTDIR;
    }
    return false;
}

} // namespace

int featheros_open(const char* path, int flags, mode_t mode)
{
    if (path == nullptr)
    {
        errno = EFAULT;
        return -1;
    }
    const int access_mode = flags & O_ACCMODE;
    if ((flags & ~KnownOpenFlags) != 0 || access_mode == O_ACCMODE)
    {
        errno = EINVAL;
        return -1;
    }
    uint64_t open_flags = 0;
    if (access_mode != O_WRONLY)
    {
        open_flags |= FeatherOS::User::OpenRead;
    }
    if (access_mode != O_RDONLY)
    {
        open_flags |= FeatherOS::User::OpenWrite;
    }
    const bool creating = (flags & O_CREAT) != 0;
    open_flags |= FeatherOS::LibC::CreateFlags(creating, (flags & O_EXCL) != 0);
    if ((flags & O_TRUNC) != 0)
    {
        open_flags |= FeatherOS::User::OpenTruncate;
    }
    if ((flags & O_APPEND) != 0)
    {
        open_flags |= FeatherOS::User::OpenAppend;
    }
    if ((flags & O_CLOEXEC) != 0)
    {
        open_flags |= FeatherOS::User::OpenCloseOnExec;
    }
    if ((flags & O_NONBLOCK) != 0)
    {
        open_flags |= FeatherOS::User::OpenNonBlocking;
    }
    if ((flags & O_NOCTTY) != 0)
    {
        open_flags |= FeatherOS::User::OpenNoControllingTerminal;
    }
    if ((flags & O_NOFOLLOW) != 0)
    {
        open_flags |= FeatherOS::User::OpenNoFollow;
    }
    return Check<int>(FeatherOS::User::OpenFile(path, open_flags,
                                                FeatherOS::LibC::OpenModeArgument(creating, mode)));
}

int open(const char* path, int flags, ...)
{
    mode_t mode = 0;
    if ((flags & O_CREAT) != 0)
    {
        va_list arguments;
        va_start(arguments, flags);
        mode = va_arg(arguments, mode_t);
        va_end(arguments);
    }
    return featheros_open(path, flags, mode);
}

int featheros_openat(int directory, const char* path, int flags, mode_t mode)
{
    return FromWorkingDirectory(directory, path) ? featheros_open(path, flags, mode) : -1;
}

int openat(int directory, const char* path, int flags, ...)
{
    mode_t mode = 0;
    if ((flags & O_CREAT) != 0)
    {
        va_list arguments;
        va_start(arguments, flags);
        mode = va_arg(arguments, mode_t);
        va_end(arguments);
    }
    return featheros_openat(directory, path, flags, mode);
}

int creat(const char* path, mode_t mode)
{
    return open(path, O_WRONLY | O_CREAT | O_TRUNC, mode);
}

ssize_t read(int descriptor, void* buffer, size_t count)
{
    return Check<ssize_t>(
        FeatherOS::User::ReadFile(static_cast<uint64_t>(descriptor), buffer, count));
}

ssize_t write(int descriptor, const void* buffer, size_t count)
{
    return Check<ssize_t>(
        FeatherOS::User::WriteFile(static_cast<uint64_t>(descriptor), buffer, count));
}

namespace
{

struct Transfer
{
    int descriptor;
    bool writing;
};

ssize_t TransferOnce(void* context, void* buffer, size_t count)
{
    const auto* transfer = static_cast<const Transfer*>(context);
    return transfer->writing ? write(transfer->descriptor, buffer, count)
                             : read(transfer->descriptor, buffer, count);
}

// Serializes the positioned calls among themselves; a plain read or write on the same open file
// from another thread can still see the moved offset.
FeatherOS::LibC::Lock positioned_lock;

ssize_t TransferAt(int descriptor, bool writing, const struct iovec* vector, int count,
                   off_t offset)
{
    if (offset < 0)
    {
        errno = EINVAL;
        return -1;
    }
    FeatherOS::LibC::Guard guard(positioned_lock);
    const off_t saved = lseek(descriptor, 0, SEEK_CUR);
    if (saved < 0 || lseek(descriptor, offset, SEEK_SET) < 0)
    {
        return -1;
    }
    Transfer transfer = {descriptor, writing};
    const ssize_t result = FeatherOS::LibC::TransferVector(vector, count, TransferOnce, &transfer);
    const int saved_errno = errno;
    lseek(descriptor, saved, SEEK_SET);
    errno = saved_errno;
    return result;
}

} // namespace

ssize_t readv(int descriptor, const struct iovec* vector, int count)
{
    Transfer transfer = {descriptor, false};
    return FeatherOS::LibC::TransferVector(vector, count, TransferOnce, &transfer);
}

ssize_t writev(int descriptor, const struct iovec* vector, int count)
{
    Transfer transfer = {descriptor, true};
    return FeatherOS::LibC::TransferVector(vector, count, TransferOnce, &transfer);
}

ssize_t preadv(int descriptor, const struct iovec* vector, int count, off_t offset)
{
    return TransferAt(descriptor, false, vector, count, offset);
}

ssize_t pwritev(int descriptor, const struct iovec* vector, int count, off_t offset)
{
    return TransferAt(descriptor, true, vector, count, offset);
}

ssize_t pread(int descriptor, void* buffer, size_t count, off_t offset)
{
    struct iovec vector = {buffer, count};
    return TransferAt(descriptor, false, &vector, 1, offset);
}

ssize_t pwrite(int descriptor, const void* buffer, size_t count, off_t offset)
{
    struct iovec vector = {const_cast<void*>(buffer), count};
    return TransferAt(descriptor, true, &vector, 1, offset);
}

int close(int descriptor)
{
    return Check<int>(FeatherOS::User::CloseFile(static_cast<uint64_t>(descriptor)));
}

int pipe(int descriptors[2])
{
    return pipe2(descriptors, 0);
}

int pipe2(int descriptors[2], int flags)
{
    if ((flags & ~(O_CLOEXEC | O_NONBLOCK)) != 0)
    {
        errno = EINVAL;
        return -1;
    }
    uint64_t pipe_flags = 0;
    if ((flags & O_CLOEXEC) != 0)
    {
        pipe_flags |= FeatherOS::User::PipeCloseOnExec;
    }
    if ((flags & O_NONBLOCK) != 0)
    {
        pipe_flags |= FeatherOS::User::PipeNonBlocking;
    }
    uint64_t ends[2] = {};
    if (Check<int>(FeatherOS::User::CreatePipe(ends, pipe_flags)) < 0)
    {
        return -1;
    }
    descriptors[0] = static_cast<int>(ends[0]);
    descriptors[1] = static_cast<int>(ends[1]);
    return 0;
}

int dup(int descriptor)
{
    return Check<int>(FeatherOS::User::Duplicate(static_cast<uint64_t>(descriptor), 0, 0));
}

int dup2(int descriptor, int target)
{
    if (target < 0)
    {
        errno = EBADF;
        return -1;
    }
    return Check<int>(FeatherOS::User::Duplicate(static_cast<uint64_t>(descriptor),
                                                 static_cast<uint64_t>(target),
                                                 FeatherOS::User::DuplicateExact));
}

int dup3(int descriptor, int target, int flags)
{
    uint64_t kernel_flags = 0;
    if (!FeatherOS::LibC::DuplicateThreeFlags(descriptor, target, flags, &kernel_flags))
    {
        errno = EINVAL;
        return -1;
    }
    return Check<int>(FeatherOS::User::Duplicate(static_cast<uint64_t>(descriptor),
                                                 static_cast<uint64_t>(target), kernel_flags));
}

int ftruncate(int descriptor, off_t length)
{
    return Check<int>(FeatherOS::User::Truncate(static_cast<uint64_t>(descriptor),
                                                static_cast<uint64_t>(length)));
}

int featheros_fcntl(int descriptor, int command, intptr_t value)
{
    // Every supported command takes an int, if anything.
    const auto argument = static_cast<int>(value);
    const auto target = static_cast<uint64_t>(descriptor);
    switch (command)
    {
    case F_DUPFD:
    case F_DUPFD_CLOEXEC:
        if (argument < 0)
        {
            errno = EINVAL;
            return -1;
        }
        return Check<int>(FeatherOS::User::Duplicate(
            target, static_cast<uint64_t>(argument),
            command == F_DUPFD_CLOEXEC ? FeatherOS::User::DuplicateCloseOnExec : 0));
    case F_GETFD:
    case F_SETFD:
    {
        const uint64_t requested =
            (argument & FD_CLOEXEC) != 0 ? FeatherOS::User::DescriptorCloseOnExec : 0;
        const int flags =
            Check<int>(FeatherOS::User::DescriptorFlags(target, command == F_SETFD, requested));
        if (flags < 0 || command == F_SETFD)
        {
            return flags < 0 ? -1 : 0;
        }
        return (static_cast<uint64_t>(flags) & FeatherOS::User::DescriptorCloseOnExec) != 0
                   ? FD_CLOEXEC
                   : 0;
    }
    case F_GETFL:
    case F_SETFL:
    {
        uint64_t requested = 0;
        if ((argument & O_APPEND) != 0)
        {
            requested |= FeatherOS::User::OpenAppend;
        }
        if ((argument & O_NONBLOCK) != 0)
        {
            requested |= FeatherOS::User::OpenNonBlocking;
        }
        const uint64_t result =
            FeatherOS::User::FileStatusFlags(target, command == F_SETFL, requested);
        if (Check<int>(result) < 0)
        {
            return -1;
        }
        if (command == F_SETFL)
        {
            return 0;
        }
        const bool readable = (result & FeatherOS::User::OpenRead) != 0;
        const bool writable = (result & FeatherOS::User::OpenWrite) != 0;
        int flags = readable && writable ? O_RDWR : (writable ? O_WRONLY : O_RDONLY);
        if ((result & FeatherOS::User::OpenAppend) != 0)
        {
            flags |= O_APPEND;
        }
        if ((result & FeatherOS::User::OpenNonBlocking) != 0)
        {
            flags |= O_NONBLOCK;
        }
        return flags;
    }
    default:
        errno = EINVAL;
        return -1;
    }
}

namespace
{

// Only one process uses a file at a time in practice, so record locks are always granted and
// never conflict; the descriptor and the request are still checked.
int RecordLock(int descriptor, int command, struct flock* lock)
{
    if (featheros_fcntl(descriptor, F_GETFD, 0) < 0)
    {
        return -1;
    }
    if (lock == nullptr)
    {
        errno = EFAULT;
        return -1;
    }
    if (lock->l_type != F_RDLCK && lock->l_type != F_WRLCK && lock->l_type != F_UNLCK)
    {
        errno = EINVAL;
        return -1;
    }
    if (command == F_GETLK)
    {
        lock->l_type = F_UNLCK;
    }
    return 0;
}

} // namespace

int fcntl(int descriptor, int command, ...)
{
    va_list arguments;
    va_start(arguments, command);
    if (command == F_GETLK || command == F_SETLK || command == F_SETLKW)
    {
        auto* lock = va_arg(arguments, struct flock*);
        va_end(arguments);
        return RecordLock(descriptor, command, lock);
    }
    const int argument = command == F_GETFD || command == F_GETFL ? 0 : va_arg(arguments, int);
    va_end(arguments);
    return featheros_fcntl(descriptor, command, argument);
}

off_t lseek(int descriptor, off_t offset, int whence)
{
    if (whence != SEEK_SET && whence != SEEK_CUR && whence != SEEK_END)
    {
        errno = EINVAL;
        return -1;
    }
    return Check<off_t>(FeatherOS::User::SeekFile(static_cast<uint64_t>(descriptor),
                                                  static_cast<uint64_t>(offset),
                                                  static_cast<uint64_t>(whence)));
}

int unlink(const char* path)
{
    return Check<int>(FeatherOS::User::RemoveFile(path));
}

ssize_t readlink(const char* path, char* buffer, size_t size)
{
    return Check<ssize_t>(FeatherOS::User::ReadLink(path, buffer, size));
}

int symlink(const char* target, const char* path)
{
    return Check<int>(FeatherOS::User::SymbolicLink(target, path));
}

int link(const char* from, const char* to)
{
    return Check<int>(FeatherOS::User::Link(from, to));
}

ssize_t readlinkat(int directory, const char* path, char* buffer, size_t size)
{
    return FromWorkingDirectory(directory, path) ? readlink(path, buffer, size) : -1;
}

int symlinkat(const char* target, int directory, const char* path)
{
    return FromWorkingDirectory(directory, path) ? symlink(target, path) : -1;
}

int linkat(int from_directory, const char* from, int to_directory, const char* to, int flags)
{
    if ((flags & ~AT_SYMLINK_FOLLOW) != 0)
    {
        errno = EINVAL;
        return -1;
    }
    if (!FromWorkingDirectory(from_directory, from) || !FromWorkingDirectory(to_directory, to))
    {
        return -1;
    }
    if ((flags & AT_SYMLINK_FOLLOW) == 0)
    {
        return link(from, to);
    }
    char resolved[PATH_MAX];
    return realpath(from, resolved) == nullptr ? -1 : link(resolved, to);
}

int renameat2(int from_directory, const char* from, int to_directory, const char* to,
              unsigned int flags)
{
    if ((flags & ~static_cast<unsigned int>(RENAME_NOREPLACE)) != 0)
    {
        errno = EINVAL;
        return -1;
    }
    if (!FromWorkingDirectory(from_directory, from) || !FromWorkingDirectory(to_directory, to))
    {
        return -1;
    }
    return Check<int>(FeatherOS::User::Rename(
        from, to, (flags & RENAME_NOREPLACE) != 0 ? FeatherOS::User::RenameNoReplace : 0));
}

int renameat(int from_directory, const char* from, int to_directory, const char* to)
{
    return renameat2(from_directory, from, to_directory, to, 0);
}

// The kernel walks the path as open would, and fails if the file does not exist.
char* realpath(const char* path, char* resolved)
{
    if (path == nullptr)
    {
        errno = EINVAL;
        return nullptr;
    }
    if (path[0] == '\0')
    {
        errno = ENOENT;
        return nullptr;
    }
    char* buffer = resolved != nullptr ? resolved : static_cast<char*>(malloc(PATH_MAX));
    if (buffer == nullptr)
    {
        errno = ENOMEM;
        return nullptr;
    }
    if (Check<int64_t>(FeatherOS::User::ResolvePath(path, buffer, PATH_MAX)) < 0)
    {
        if (resolved == nullptr)
        {
            free(buffer);
        }
        return nullptr;
    }
    return buffer;
}

int fchmodat(int directory, const char* path, mode_t mode, int flags)
{
    if ((flags & ~AT_SYMLINK_NOFOLLOW) != 0)
    {
        errno = EINVAL;
        return -1;
    }
    if (!FromWorkingDirectory(directory, path))
    {
        return -1;
    }
    if ((flags & AT_SYMLINK_NOFOLLOW) != 0)
    {
        errno = ENOTSUP;
        return -1;
    }
    return chmod(path, mode);
}

void sync()
{
    Check<int>(FeatherOS::User::SyncFilesystems());
}

int fsync(int descriptor)
{
    struct stat status;
    if (fstat(descriptor, &status) != 0)
    {
        return -1;
    }
    sync();
    return 0;
}

int fdatasync(int descriptor)
{
    return fsync(descriptor);
}

int rmdir(const char* path)
{
    return Check<int>(FeatherOS::User::RemoveDirectory(path));
}

int mkdir(const char* path, mode_t mode)
{
    return Check<int>(
        FeatherOS::User::MakeDirectory(path, FeatherOS::LibC::DirectoryModeArgument(mode)));
}

int chown(const char* path, uid_t user, gid_t group)
{
    return Check<int>(FeatherOS::User::ChangeOwner(path, user, group));
}

int lchown(const char* path, uid_t user, gid_t group)
{
    return Check<int>(
        FeatherOS::User::ChangeOwner(path, user, group, FeatherOS::User::ChangeNoFollow));
}

int fchown(int descriptor, uid_t user, gid_t group)
{
    return Check<int>(
        FeatherOS::User::FileChangeOwner(static_cast<uint64_t>(descriptor), user, group));
}

int fchownat(int directory, const char* path, uid_t user, gid_t group, int flags)
{
    bool no_follow = false;
    if (!FeatherOS::LibC::OwnerAtFlags(flags, &no_follow))
    {
        errno = EINVAL;
        return -1;
    }
    if (!FromWorkingDirectory(directory, path))
    {
        return -1;
    }
    return no_follow ? lchown(path, user, group) : chown(path, user, group);
}

namespace
{

constexpr long NanosecondsPerMicrosecond = 1000;

static_assert(UTIME_NOW == FeatherOS::User::TimeNow && UTIME_OMIT == FeatherOS::User::TimeOmit);

FeatherOS::User::FileTime ToFileTime(const timespec& time)
{
    if (time.tv_nsec == UTIME_NOW || time.tv_nsec == UTIME_OMIT)
    {
        return {0, static_cast<uint32_t>(time.tv_nsec), 0};
    }
    // Out of range counts stay invalid for the kernel to refuse.
    return {static_cast<int64_t>(time.tv_sec),
            time.tv_nsec < 0 || time.tv_nsec >= 1000000000 ? 1000000000
                                                           : static_cast<uint32_t>(time.tv_nsec),
            0};
}

FeatherOS::User::FileTimeChange ToChange(const timespec times[2])
{
    return {ToFileTime(times[0]), ToFileTime(times[1])};
}

int SetTimes(const char* path, const struct timeval times[2], uint64_t flags)
{
    if (times == nullptr)
    {
        return Check<int>(FeatherOS::User::SetFileTimes(path, nullptr, flags));
    }
    timespec converted[2];
    for (int index = 0; index < 2; ++index)
    {
        if (times[index].tv_usec < 0 || times[index].tv_usec >= 1000000)
        {
            errno = EINVAL;
            return -1;
        }
        converted[index] = {times[index].tv_sec,
                            static_cast<long>(times[index].tv_usec) * NanosecondsPerMicrosecond};
    }
    const FeatherOS::User::FileTimeChange change = ToChange(converted);
    return Check<int>(FeatherOS::User::SetFileTimes(path, &change, flags));
}

} // namespace

int utimensat(int directory, const char* path, const struct timespec times[2], int flags)
{
    if ((flags & ~AT_SYMLINK_NOFOLLOW) != 0)
    {
        errno = EINVAL;
        return -1;
    }
    if (!FromWorkingDirectory(directory, path))
    {
        return -1;
    }
    const uint64_t kernel_flags =
        (flags & AT_SYMLINK_NOFOLLOW) != 0 ? FeatherOS::User::ChangeNoFollow : 0;
    if (times == nullptr)
    {
        return Check<int>(FeatherOS::User::SetFileTimes(path, nullptr, kernel_flags));
    }
    const FeatherOS::User::FileTimeChange change = ToChange(times);
    return Check<int>(FeatherOS::User::SetFileTimes(path, &change, kernel_flags));
}

int futimens(int descriptor, const struct timespec times[2])
{
    if (times == nullptr)
    {
        return Check<int>(
            FeatherOS::User::FileSetFileTimes(static_cast<uint64_t>(descriptor), nullptr));
    }
    const FeatherOS::User::FileTimeChange change = ToChange(times);
    return Check<int>(
        FeatherOS::User::FileSetFileTimes(static_cast<uint64_t>(descriptor), &change));
}

int utimes(const char* path, const struct timeval times[2])
{
    return SetTimes(path, times, 0);
}

int lutimes(const char* path, const struct timeval times[2])
{
    return SetTimes(path, times, FeatherOS::User::ChangeNoFollow);
}

int utime(const char* path, const struct utimbuf* times)
{
    if (times == nullptr)
    {
        return Check<int>(FeatherOS::User::SetFileTimes(path, nullptr, 0));
    }
    const timespec converted[2] = {{times->actime, 0}, {times->modtime, 0}};
    const FeatherOS::User::FileTimeChange change = ToChange(converted);
    return Check<int>(FeatherOS::User::SetFileTimes(path, &change, 0));
}

int chdir(const char* path)
{
    return Check<int>(FeatherOS::User::ChangeDirectory(path));
}

// A null buffer is not supported; POSIX leaves allocating one to the implementation.
char* getcwd(char* buffer, size_t size)
{
    if (buffer == nullptr || size == 0)
    {
        errno = EINVAL;
        return nullptr;
    }
    return Check<int64_t>(FeatherOS::User::CurrentDirectory(buffer, size)) < 0 ? nullptr : buffer;
}

int access(const char* path, int mode)
{
    if ((mode & ~(R_OK | W_OK | X_OK)) != 0)
    {
        errno = EINVAL;
        return -1;
    }
    static_assert(R_OK == FeatherOS::User::AccessRead && W_OK == FeatherOS::User::AccessWrite &&
                      X_OK == FeatherOS::User::AccessExecute,
                  "access takes the kernel's bits");
    return Check<int>(FeatherOS::User::Access(path, static_cast<uint64_t>(mode)));
}

// Devices under /dev are character devices too, so the kernel's file type tells terminals
// apart.
int isatty(int descriptor)
{
    FeatherOS::User::FileStatus status{};
    if (descriptor < 0 ||
        Check<int>(FeatherOS::User::StatDescriptor(static_cast<uint64_t>(descriptor), &status)) < 0)
    {
        return 0;
    }
    if (status.type != FeatherOS::User::FileType::Terminal)
    {
        errno = ENOTTY;
        return 0;
    }
    return 1;
}

// The kernel's Sleep is never cut short, so the whole time always passes. It takes at most a day
// per call.
unsigned int sleep(unsigned int seconds)
{
    struct timespec duration = {static_cast<time_t>(seconds), 0};
    struct timespec remaining = {0, 0};
    if (nanosleep(&duration, &remaining) == 0)
    {
        return 0;
    }
    // Rounded up, so a sleep cut short never reports that no time was left.
    return static_cast<unsigned int>(remaining.tv_sec) + (remaining.tv_nsec > 0 ? 1 : 0);
}

int usleep(unsigned int microseconds)
{
    const struct timespec duration = {static_cast<time_t>(microseconds / 1000000),
                                      static_cast<long>(microseconds % 1000000) * 1000};
    return nanosleep(&duration, nullptr);
}

// The kernel takes a negative increment as its two's-complement value. Shrinking below the start
// of the heap fails with EINVAL, and growing past the page limit with ENOMEM.
void* sbrk(intptr_t increment)
{
    const uint64_t previous = FeatherOS::User::ExtendHeap(static_cast<uint64_t>(increment));
    if (FeatherOS::User::IsSyscallError(previous))
    {
        errno = increment < 0 ? EINVAL : ENOMEM;
        return reinterpret_cast<void*>(-1);
    }
    return reinterpret_cast<void*>(previous);
}

int sched_getcpu()
{
    return static_cast<int>(FeatherOS::User::CurrentCpu());
}

int sched_yield()
{
    FeatherOS::User::Syscall(FeatherOS::User::SyscallNumber::Sleep, 0);
    return 0;
}

int reboot(int command)
{
    if (command != RB_AUTOBOOT && command != RB_POWER_OFF)
    {
        errno = EINVAL;
        return -1;
    }
    return Check<int>(FeatherOS::User::Shutdown(command == RB_POWER_OFF
                                                    ? FeatherOS::User::ShutdownPowerOff
                                                    : FeatherOS::User::ShutdownRestart));
}

pid_t getpid()
{
    return static_cast<pid_t>(FeatherOS::User::ProcessId());
}

long sysconf(int name)
{
    if (name == _SC_OPEN_MAX)
    {
        rlimit limits = {};
        return getrlimit(RLIMIT_NOFILE, &limits) != 0 ? -1 : static_cast<long>(limits.rlim_cur);
    }
    if (name == _SC_PAGESIZE)
    {
        return 4096;
    }
    if (name == _SC_ARG_MAX)
    {
        return ARG_MAX;
    }
    if (name == _SC_GETPW_R_SIZE_MAX)
    {
        return 1024;
    }
    if (name != _SC_NPROCESSORS_CONF && name != _SC_NPROCESSORS_ONLN)
    {
        errno = EINVAL;
        return -1;
    }
    // Every CPU the kernel started is online, so both counts are the same.
    const int descriptor = open("/proc/stat", O_RDONLY);
    char text[256];
    const ssize_t length = descriptor < 0 ? -1 : read(descriptor, text, sizeof(text) - 1);
    if (descriptor >= 0)
    {
        close(descriptor);
    }
    if (length <= 0)
    {
        return -1;
    }
    text[length] = '\0';
    const char* cpus = strstr(text, "Cpus:\t");
    return cpus == nullptr ? -1 : strtol(cpus + 6, nullptr, 10);
}

pid_t getpgrp()
{
    return static_cast<pid_t>(FeatherOS::User::ProcessGroup(0));
}

pid_t getpgid(pid_t pid)
{
    if (pid < 0)
    {
        errno = EINVAL;
        return -1;
    }
    const uint64_t group = FeatherOS::User::ProcessGroup(static_cast<uint64_t>(pid));
    if (group == FeatherOS::User::SyscallErrorNotFound)
    {
        errno = ESRCH;
        return -1;
    }
    return static_cast<pid_t>(group);
}

pid_t tcgetpgrp(int descriptor)
{
    if (descriptor < 0)
    {
        errno = EBADF;
        return -1;
    }
    return Check<pid_t>(
        FeatherOS::User::ForegroundGroup(static_cast<uint64_t>(descriptor), false, 0));
}

int tcsetpgrp(int descriptor, pid_t group)
{
    if (descriptor < 0)
    {
        errno = EBADF;
        return -1;
    }
    if (group <= 0)
    {
        errno = EINVAL;
        return -1;
    }
    return Check<int>(FeatherOS::User::ForegroundGroup(static_cast<uint64_t>(descriptor), true,
                                                       static_cast<uint64_t>(group))) < 0
               ? -1
               : 0;
}

pid_t setsid()
{
    return Check<pid_t>(FeatherOS::User::CreateSession());
}

pid_t getsid(pid_t pid)
{
    if (pid < 0)
    {
        errno = EINVAL;
        return -1;
    }
    const uint64_t session = FeatherOS::User::SessionId(static_cast<uint64_t>(pid));
    if (session == FeatherOS::User::SyscallErrorNotFound)
    {
        errno = ESRCH;
        return -1;
    }
    return static_cast<pid_t>(session);
}

pid_t getppid()
{
    return static_cast<pid_t>(FeatherOS::User::ParentProcessId());
}

void _exit(int status)
{
    _Exit(status);
}
