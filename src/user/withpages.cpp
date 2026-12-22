#include <errno.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char** environ;

// withpages <pages> <program> [arguments...]: runs a program under a raised page limit (needs the
// Identity right above the default), prints its wall time and exits with its status.
int main(int argc, char** argv)
{
    if (argc < 3)
    {
        fprintf(stderr, "usage: withpages <pages> <program> [arguments...]\n");
        return 2;
    }
    char* end = nullptr;
    const unsigned long pages = strtoul(argv[1], &end, 10);
    if (end == argv[1] || *end != '\0' || pages == 0)
    {
        fprintf(stderr, "withpages: bad page count '%s'\n", argv[1]);
        return 2;
    }
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    const int limit = posix_spawnattr_setpagelimit_np(&attributes, pages);
    if (limit != 0)
    {
        fprintf(stderr, "withpages: %s\n", strerror(limit));
        return 2;
    }
    timespec started{};
    clock_gettime(CLOCK_MONOTONIC, &started);
    pid_t child = 0;
    const int result = posix_spawn(&child, argv[2], nullptr, &attributes, argv + 2, environ);
    posix_spawnattr_destroy(&attributes);
    if (result != 0)
    {
        fprintf(stderr, "withpages: %s: %s\n", argv[2], strerror(result));
        return 127;
    }
    int status = 0;
    if (waitpid(child, &status, 0) != child)
    {
        fprintf(stderr, "withpages: waitpid: %s\n", strerror(errno));
        return 1;
    }
    timespec ended{};
    clock_gettime(CLOCK_MONOTONIC, &ended);
    fprintf(stderr, "withpages: %ld ms\n",
            static_cast<long>((ended.tv_sec - started.tv_sec) * 1000 +
                              (ended.tv_nsec - started.tv_nsec) / 1000000));
    if (WIFEXITED(status))
    {
        return WEXITSTATUS(status);
    }
    fprintf(stderr, "withpages: %s ended by signal %d\n", argv[2], WTERMSIG(status));
    return 128 + WTERMSIG(status);
}
