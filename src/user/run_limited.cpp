#include "run_limited.h"

#include <errno.h>
#include <spawn.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

namespace FeatherOS::User
{

int RunWithPageLimit(const char* who, const char* program, char* const* argv, unsigned long pages)
{
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    const int limit = posix_spawnattr_setpagelimit_np(&attributes, pages);
    if (limit != 0)
    {
        fprintf(stderr, "%s: %lu pages: %s\n", who, pages, strerror(limit));
        return 127;
    }
    pid_t child = 0;
    const int result = posix_spawn(&child, program, nullptr, &attributes, argv, environ);
    posix_spawnattr_destroy(&attributes);
    if (result != 0)
    {
        fprintf(stderr, "%s: %s: %s\n", who, program, strerror(result));
        return 127;
    }
    int status = 0;
    while (waitpid(child, &status, 0) < 0)
    {
        if (errno != EINTR)
        {
            fprintf(stderr, "%s: waitpid: %s\n", who, strerror(errno));
            return 1;
        }
    }
    if (WIFEXITED(status))
    {
        return WEXITSTATUS(status);
    }
    fprintf(stderr, "%s: %s ended by signal %d\n", who, program, WTERMSIG(status));
    return 128 + WTERMSIG(status);
}

} // namespace FeatherOS::User
