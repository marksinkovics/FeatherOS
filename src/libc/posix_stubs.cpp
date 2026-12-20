#include <errno.h>
#include <pwd.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/time.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

namespace
{

constexpr char HostName[] = "featheros";

bool CopyText(char* target, size_t capacity, const char* text)
{
    const size_t length = strlen(text);
    if (length >= capacity)
    {
        return false;
    }
    memcpy(target, text, length + 1);
    return true;
}

// Moves each string of entry into buffer, so the result outlives getpw*'s shared storage.
int CopyPasswd(const struct passwd* found, struct passwd* entry, char* buffer, size_t size,
               struct passwd** result)
{
    *result = nullptr;
    if (found == nullptr)
    {
        return 0;
    }
    *entry = *found;
    char** fields[] = {&entry->pw_name, &entry->pw_passwd, &entry->pw_gecos, &entry->pw_dir,
                       &entry->pw_shell};
    size_t used = 0;
    for (char** field : fields)
    {
        const char* text = *field != nullptr ? *field : "";
        const size_t length = strlen(text) + 1;
        if (length > size - used)
        {
            return ERANGE;
        }
        memcpy(buffer + used, text, length);
        *field = buffer + used;
        used += length;
    }
    *result = entry;
    return 0;
}

} // namespace

int gethostname(char* name, size_t size)
{
    if (!CopyText(name, size, HostName))
    {
        errno = ENAMETOOLONG;
        return -1;
    }
    return 0;
}

int sethostname(const char* /*name*/, size_t /*size*/)
{
    errno = ENOSYS;
    return -1;
}

int uname(struct utsname* name)
{
    if (name == nullptr)
    {
        errno = EFAULT;
        return -1;
    }
    memset(name, 0, sizeof(*name));
    CopyText(name->sysname, sizeof(name->sysname), "FeatherOS");
    CopyText(name->nodename, sizeof(name->nodename), HostName);
    CopyText(name->release, sizeof(name->release), "0");
    CopyText(name->version, sizeof(name->version), "0");
#if defined(__x86_64__)
    CopyText(name->machine, sizeof(name->machine), "x86_64");
#else
    CopyText(name->machine, sizeof(name->machine), "aarch64");
#endif
    return 0;
}

pid_t fork()
{
    errno = ENOSYS;
    return -1;
}

int execve(const char* /*path*/, char* const /*arguments*/[], char* const /*environment*/[])
{
    errno = ENOSYS;
    return -1;
}

int execv(const char* /*path*/, char* const /*arguments*/[])
{
    errno = ENOSYS;
    return -1;
}

int execvp(const char* /*file*/, char* const /*arguments*/[])
{
    errno = ENOSYS;
    return -1;
}

unsigned int alarm(unsigned int /*seconds*/)
{
    return 0;
}

int mprotect(void* /*address*/, size_t /*length*/, int /*protection*/)
{
    errno = ENOSYS;
    return -1;
}

int madvise(void* /*address*/, size_t /*length*/, int /*advice*/)
{
    errno = ENOSYS;
    return -1;
}

int msync(void* /*address*/, size_t /*length*/, int /*flags*/)
{
    errno = ENOSYS;
    return -1;
}

void* aligned_alloc(size_t alignment, size_t size)
{
    void* pointer = nullptr;
    const int error = posix_memalign(&pointer, alignment, size);
    if (error != 0)
    {
        errno = error;
        return nullptr;
    }
    return pointer;
}

uint32_t arc4random()
{
    uint32_t value = 0;
    arc4random_buf(&value, sizeof(value));
    return value;
}

int strerror_r(int error, char* buffer, size_t size)
{
    return CopyText(buffer, size, strerror(error)) ? 0 : ERANGE;
}

int getpwnam_r(const char* name, struct passwd* entry, char* buffer, size_t size,
               struct passwd** result)
{
    return CopyPasswd(getpwnam(name), entry, buffer, size, result);
}

int getpwuid_r(uid_t uid, struct passwd* entry, char* buffer, size_t size, struct passwd** result)
{
    return CopyPasswd(getpwuid(uid), entry, buffer, size, result);
}

int gettimeofday(struct timeval* time, void* /*zone*/)
{
    if (time == nullptr)
    {
        return 0;
    }
    timespec now = {};
    if (clock_gettime(CLOCK_REALTIME, &now) != 0)
    {
        return -1;
    }
    time->tv_sec = now.tv_sec;
    time->tv_usec = static_cast<suseconds_t>(now.tv_nsec / 1000);
    return 0;
}

// No CPU time or fault counts are kept per process: every field is zero.
int getrusage(int who, struct rusage* usage)
{
    if (who != RUSAGE_SELF && who != RUSAGE_CHILDREN)
    {
        errno = EINVAL;
        return -1;
    }
    if (usage == nullptr)
    {
        errno = EFAULT;
        return -1;
    }
    memset(usage, 0, sizeof(*usage));
    return 0;
}

pid_t wait4(pid_t pid, int* status, int options, struct rusage* usage)
{
    const pid_t result = waitpid(pid, status, options);
    if (result > 0 && usage != nullptr)
    {
        memset(usage, 0, sizeof(*usage));
    }
    return result;
}
