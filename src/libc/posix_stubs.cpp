#include <errno.h>
#include <fcntl.h>
#include <pwd.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <syslog.h>
#include <termios.h>
#include <utime.h>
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

namespace
{

constexpr size_t MaxExecArguments = 256;

// Reads the null-terminated argument list after first; false when it does not fit.
bool GatherArguments(const char* first, va_list list, const char* (&vector)[MaxExecArguments + 1],
                     char* const** environment)
{
    size_t count = 0;
    const char* argument = first;
    while (argument != nullptr)
    {
        if (count == MaxExecArguments)
        {
            return false;
        }
        vector[count++] = argument;
        argument = va_arg(list, const char*);
    }
    vector[count] = nullptr;
    if (environment != nullptr)
    {
        *environment = va_arg(list, char* const*);
    }
    return true;
}

} // namespace

int execl(const char* path, const char* argument, ...)
{
    const char* vector[MaxExecArguments + 1];
    va_list list;
    va_start(list, argument);
    const bool fits = GatherArguments(argument, list, vector, nullptr);
    va_end(list);
    if (!fits)
    {
        errno = E2BIG;
        return -1;
    }
    return execv(path, const_cast<char* const*>(vector));
}

int execlp(const char* file, const char* argument, ...)
{
    const char* vector[MaxExecArguments + 1];
    va_list list;
    va_start(list, argument);
    const bool fits = GatherArguments(argument, list, vector, nullptr);
    va_end(list);
    if (!fits)
    {
        errno = E2BIG;
        return -1;
    }
    return execvp(file, const_cast<char* const*>(vector));
}

int execle(const char* path, const char* argument, ...)
{
    const char* vector[MaxExecArguments + 1];
    char* const* environment = nullptr;
    va_list list;
    va_start(list, argument);
    const bool fits = GatherArguments(argument, list, vector, &environment);
    va_end(list);
    if (!fits)
    {
        errno = E2BIG;
        return -1;
    }
    return execve(path, const_cast<char* const*>(vector), environment);
}

int getpagesize(void)
{
    return 4096;
}

char* getpass(const char* prompt)
{
    static char buffer[128];
    int descriptor = open("/dev/tty", O_RDWR);
    const bool own = descriptor >= 0;
    if (!own)
    {
        descriptor = STDIN_FILENO;
    }
    struct termios saved;
    const bool changed = tcgetattr(descriptor, &saved) == 0;
    if (changed)
    {
        struct termios quiet = saved;
        quiet.c_lflag &= ~static_cast<tcflag_t>(ECHO);
        tcsetattr(descriptor, TCSAFLUSH, &quiet);
    }
    if (prompt != nullptr)
    {
        write(own ? descriptor : STDERR_FILENO, prompt, strlen(prompt));
    }
    size_t length = 0;
    char byte;
    while (read(descriptor, &byte, 1) == 1 && byte != '\n')
    {
        if (length < sizeof(buffer) - 1)
        {
            buffer[length++] = byte;
        }
    }
    buffer[length] = '\0';
    if (changed)
    {
        tcsetattr(descriptor, TCSAFLUSH, &saved);
        write(own ? descriptor : STDERR_FILENO, "\n", 1);
    }
    if (own)
    {
        close(descriptor);
    }
    return buffer;
}

int utime(const char* /*path*/, const struct utimbuf* /*times*/)
{
    errno = ENOSYS;
    return -1;
}

int utimes(const char* /*path*/, const struct timeval /*times*/[2])
{
    errno = ENOSYS;
    return -1;
}

int setitimer(int which, const struct itimerval* /*value*/, struct itimerval* old_value)
{
    if (which < ITIMER_REAL || which > ITIMER_PROF)
    {
        errno = EINVAL;
        return -1;
    }
    if (old_value != nullptr)
    {
        *old_value = {};
    }
    return 0;
}

int getitimer(int which, struct itimerval* value)
{
    if (which < ITIMER_REAL || which > ITIMER_PROF || value == nullptr)
    {
        errno = EINVAL;
        return -1;
    }
    *value = {};
    return 0;
}

void openlog(const char* /*identity*/, int /*options*/, int /*facility*/) {}

void syslog(int /*priority*/, const char* /*format*/, ...) {}

void vsyslog(int /*priority*/, const char* /*format*/, va_list /*arguments*/) {}

void closelog(void) {}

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
