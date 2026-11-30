#include "command_line.h"

#include <errno.h>
#include <spawn.h>
#include <stdio.h>
#include <string.h>
#include <sys/reboot.h>
#include <sys/wait.h>
#include <unistd.h>

// Runs two processes: the launcher keeps starting idle children, and the one it starts as a
// session leader shuts the system down while it does. The launcher and its ancestors survive the
// shutdown, so it is the one that sees the kernel refuse a start.
namespace
{

constexpr char Help[] =
    "usage: shutdownrace <poweroff|restart>\n"
    "Test for the kernel's shutdown: starts idle children without pause, shuts\n"
    "down after 20 ms, and reports whether starting a process was refused\n"
    "(ESHUTDOWN) once the shutdown began. Never returns.";

constexpr char CallerFlag[] = "--caller";
constexpr char IdleFlag[] = "--idle";
// The children are this program with a large zeroed segment, which the kernel maps while it
// loads them: it makes the load, between the new process's record and its task, a large part of
// every start, so the shutdown is likely to begin inside one.
volatile unsigned char loading_weight[8 * 1024 * 1024];
// Short, so the launcher is still starting its first children, each of them in the middle of a
// spawn for most of the time, when the shutdown begins.
constexpr unsigned DelayMilliseconds = 20;

int RunCaller(const char* action)
{
    usleep(DelayMilliseconds * 1000);
    reboot(strcmp(action, "poweroff") == 0 ? RB_POWER_OFF : RB_AUTOBOOT);
    printf("shutdownrace: reboot: %s\n", strerror(errno));
    return 1;
}

int RunLauncher(char* action)
{
    char program[] = "shutdownrace";
    char flag[sizeof(CallerFlag)];
    strcpy(flag, CallerFlag);
    char* const caller_arguments[] = {program, flag, action, nullptr};
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETSID);
    pid_t caller = 0;
    const int started =
        posix_spawnp(&caller, "shutdownrace", nullptr, &attributes, caller_arguments, environ);
    posix_spawnattr_destroy(&attributes);
    if (started != 0)
    {
        printf("shutdownrace: cannot start the caller: %s\n", strerror(started));
        return 1;
    }

    char idle_flag[sizeof(IdleFlag)];
    strcpy(idle_flag, IdleFlag);
    char* const idle_arguments[] = {program, idle_flag, nullptr};
    unsigned long long spawned = 0;
    for (;;)
    {
        // Reaping keeps the child limit from filling with the ones the shutdown killed.
        int status = 0;
        while (waitpid(-1, &status, WNOHANG) > 0)
        {
        }
        pid_t child = 0;
        const int error =
            posix_spawnp(&child, "shutdownrace", nullptr, nullptr, idle_arguments, environ);
        if (error == 0)
        {
            ++spawned;
            continue;
        }
        if (error == ESHUTDOWN)
        {
            printf("shutdownrace: spawn refused during shutdown after %llu children\n", spawned);
            break;
        }
        // The child limit: wait for the children to end.
        usleep(1000);
    }
    for (;;)
    {
        usleep(1000 * 1000);
    }
}

} // namespace

int main(int argc, char** argv)
{
    if (FeatherOS::User::HelpRequested(argc, argv))
    {
        puts(Help);
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], IdleFlag) == 0)
    {
        loading_weight[0] = 1;
        for (;;)
        {
            usleep(1000 * 1000);
        }
    }
    if (argc == 3 && strcmp(argv[1], CallerFlag) == 0)
    {
        return RunCaller(argv[2]);
    }
    if (argc != 2 || (strcmp(argv[1], "poweroff") != 0 && strcmp(argv[1], "restart") != 0))
    {
        puts("usage: shutdownrace <poweroff|restart>");
        return 1;
    }
    return RunLauncher(argv[1]);
}
