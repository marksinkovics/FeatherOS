#include "command_line.h"
#include "syscall.h"

#include <errno.h>
#include <fcntl.h>
#include <featheros/security.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

namespace
{

namespace User = FeatherOS::User;

constexpr int DescriptorsShown = 16;
constexpr int GoPolls = 400;
constexpr int SoiledVariables = User::MaximumEnvironmentVariables - 1;
constexpr int SoiledDescriptor = 9;
constexpr int SoiledLimit = 3;

struct Text
{
    char data[1024];
    size_t length;

    void Add(const char* format, ...) __attribute__((format(printf, 2, 3)))
    {
        va_list arguments;
        va_start(arguments, format);
        const int added = vsnprintf(data + length, sizeof(data) - length, format, arguments);
        va_end(arguments);
        if (added > 0)
        {
            length = length + static_cast<size_t>(added) < sizeof(data)
                         ? length + static_cast<size_t>(added)
                         : sizeof(data) - 1;
        }
    }
};

void Describe(Text* text)
{
    uid_t real = 0;
    uid_t effective = 0;
    uid_t saved = 0;
    gid_t real_group = 0;
    gid_t effective_group = 0;
    gid_t saved_group = 0;
    getresuid(&real, &effective, &saved);
    getresgid(&real_group, &effective_group, &saved_group);
    text->Add("ids=%u,%u,%u,%u,%u,%u\n", real, effective, saved, real_group, effective_group,
              saved_group);

    struct feather_credentials credentials = {};
    feather_credentials(&credentials);
    text->Add("rights=%llu\n", static_cast<unsigned long long>(credentials.rights));
    text->Add("setid=%d\n", (credentials.flags & FEATHER_CREDENTIAL_SETID) != 0 ? 1 : 0);

    int count = 0;
    int poisoned = 0;
    for (char** entry = environ; entry != nullptr && *entry != nullptr; ++entry)
    {
        count += 1;
        poisoned += strncmp(*entry, "SETTEST_", 8) == 0 ? 1 : 0;
    }
    const char* path = getenv("PATH");
    text->Add("env=%d,%d,%s\n", count, poisoned, path != nullptr ? path : "-");

    char open[DescriptorsShown + 1];
    for (int descriptor = 0; descriptor < DescriptorsShown; ++descriptor)
    {
        open[descriptor] = fcntl(descriptor, F_GETFD) != -1 ? '1' : '0';
    }
    open[DescriptorsShown] = '\0';
    char byte = 'x';
    const bool null = read(0, &byte, 1) == 0 && write(1, &byte, 1) == 1 && write(2, &byte, 1) == 1;
    text->Add("fds=%s,%d\n", open, null ? 1 : 0);

    sigset_t blocked;
    sigemptyset(&blocked);
    sigprocmask(SIG_SETMASK, nullptr, &blocked);
    int masked = 0;
    int ignored = 0;
    for (int signal = 1; signal < NSIG; ++signal)
    {
        masked += sigismember(&blocked, signal) == 1 ? 1 : 0;
        struct sigaction action = {};
        ignored += sigaction(signal, nullptr, &action) == 0 && action.sa_handler == SIG_IGN ? 1 : 0;
    }
    text->Add("signals=%d,%d\n", masked, ignored);

    struct rlimit files = {};
    struct rlimit children = {};
    getrlimit(RLIMIT_NOFILE, &files);
    getrlimit(RLIMIT_NPROC, &children);
    text->Add("limits=%lu,%lu,%lu,%lu\n", files.rlim_cur, files.rlim_max, children.rlim_cur,
              children.rlim_max);

    const mode_t mask = umask(0);
    umask(mask);
    text->Add("umask=%o\n", static_cast<unsigned>(mask));
    text->Add("issetugid=%d\n", issetugid());
}

bool Save(const char* file, const Text& text)
{
    const int descriptor = open(file, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (descriptor < 0)
    {
        return false;
    }
    const bool written =
        write(descriptor, text.data, text.length) == static_cast<ssize_t>(text.length);
    close(descriptor);
    return written;
}

// What the setuid reset must undo, so that a nested copy shows the reset and not what it inherited.
int Soil(char (&environment)[User::MaximumEnvironmentSize])
{
    char name[16];
    for (int index = 0; index < SoiledVariables; ++index)
    {
        snprintf(name, sizeof(name), "SETTEST_%02d", index);
        if (setenv(name, "1", 1) != 0)
        {
            return 6;
        }
    }
    umask(0);
    for (int number = 1; number < NSIG; ++number)
    {
        if (number != SIGKILL && number != SIGSTOP && number != SIGCHLD)
        {
            signal(number, SIG_IGN);
        }
    }
    sigset_t everything;
    sigfillset(&everything);
    const int opened = open("/dev/null", O_RDONLY);
    struct rlimit limits = {};
    if (sigprocmask(SIG_SETMASK, &everything, nullptr) != 0 || opened < 0 ||
        (opened != SoiledDescriptor &&
         (dup2(opened, SoiledDescriptor) < 0 || close(opened) != 0)) ||
        getrlimit(RLIMIT_NOFILE, &limits) != 0)
    {
        return 7;
    }
    limits.rlim_cur = SoiledLimit;
    if (setrlimit(RLIMIT_NOFILE, &limits) != 0)
    {
        return 8;
    }
    size_t length = 0;
    for (char** entry = environ; *entry != nullptr; ++entry)
    {
        const size_t size = strlen(*entry) + 1;
        if (length + size + 1 > sizeof(environment))
        {
            return 9;
        }
        memcpy(environment + length, *entry, size);
        length += size;
    }
    environment[length] = '\0';
    return 0;
}

int Child(const char* line, const char* environment)
{
    const uint64_t child = User::Spawn(line, 0, environment);
    uint64_t status = 0;
    if (User::IsSyscallError(child) || User::IsSyscallError(User::Wait(child, &status)))
    {
        return 3;
    }
    return static_cast<int>(status);
}

constexpr char Usage[] = "usage: settest report|nest|hold|drop|restrict <file> [<arguments>]";
constexpr char Help[] =
    "usage: settest report|nest|hold|drop|restrict <file> [<arguments>]\n"
    "A program of the security tests (docs/design/security.md T20): it writes the ids, rights,\n"
    "environment, descriptors, signals, limits, umask and issetugid it started with to <file>.\n"
    "nest <file> <self> <plain> starts <self> and <plain> with report, writing <file>.1 and\n"
    "<file>.2; hold <file> <go> waits until <go> exists; drop gives up the setuid ids with\n"
    "setuid(getuid()), restrict cuts rights, each before reporting.";

} // namespace

int main(int argc, char** argv)
{
    if (User::HelpRequested(argc, argv))
    {
        puts(Help);
        return 0;
    }
    if (argc < 3)
    {
        puts(Usage);
        return 1;
    }
    const char* mode = argv[1];
    const char* file = argv[2];
    Text text = {};
    if (strcmp(mode, "drop") == 0)
    {
        const int result = setuid(getuid());
        const int again = seteuid(0);
        text.Add("drop=%d,%d,%d\n", result, again, again == 0 ? 0 : errno);
    }
    else if (strcmp(mode, "restrict") == 0)
    {
        const uint64_t kept = FEATHER_RIGHTS_ALL & ~(FEATHER_RIGHT_MOUNT | FEATHER_RIGHT_POWER);
        const int lowered = seteuid(getuid());
        const int cut = feather_restrict(kept);
        const int raised = seteuid(0);
        text.Add("restrict=%d,%d,%d\n", lowered, cut, raised);
    }
    else if (strcmp(mode, "report") != 0 && strcmp(mode, "nest") != 0 && strcmp(mode, "hold") != 0)
    {
        puts(Usage);
        return 1;
    }
    Describe(&text);
    if (!Save(file, text))
    {
        return 2;
    }
    if (strcmp(mode, "nest") == 0 && argc == 5)
    {
        char line[160];
        char environment[User::MaximumEnvironmentSize];
        snprintf(line, sizeof(line), "%s report %s.2", argv[4], file);
        const int plain = Child(line, nullptr);
        const int soiled = plain == 0 ? Soil(environment) : 0;
        if (plain != 0 || soiled != 0)
        {
            return plain != 0 ? plain : soiled;
        }
        snprintf(line, sizeof(line), "%s report %s.1", argv[3], file);
        return Child(line, environment);
    }
    if (strcmp(mode, "hold") == 0 && argc == 4)
    {
        struct stat information;
        for (int poll = 0; poll < GoPolls; ++poll)
        {
            if (stat(argv[3], &information) == 0)
            {
                return 0;
            }
            User::Sleep(50);
        }
        return 4;
    }
    return 0;
}
