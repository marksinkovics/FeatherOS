#include <errno.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char** environ;

static unsigned long SampledPages(pid_t child)
{
    char path[48];
    snprintf(path, sizeof(path), "/proc/%d/status", static_cast<int>(child));
    FILE* file = fopen(path, "r");
    if (file == nullptr)
    {
        return 0;
    }
    unsigned long total = 0;
    char line[96];
    while (fgets(line, sizeof(line), file) != nullptr)
    {
        const char* number = nullptr;
        if (strncmp(line, "Pages:", 6) == 0)
        {
            number = line + 6;
        }
        else if (strncmp(line, "ObjectPages:", 12) == 0)
        {
            number = line + 12;
        }
        if (number != nullptr)
        {
            total += strtoul(number, nullptr, 10);
        }
    }
    fclose(file);
    return total;
}

// withpages <pages> <program> [arguments...]: runs a program under a raised page limit (needs the
// Identity right above the default), prints its wall time and the most pages it held at a sample
// (every 20 ms, so a short spike can be missed), and exits with its status.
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
    unsigned long peak = 0;
    for (;;)
    {
        const pid_t reaped = waitpid(child, &status, WNOHANG);
        if (reaped == child)
        {
            break;
        }
        if (reaped < 0)
        {
            fprintf(stderr, "withpages: waitpid: %s\n", strerror(errno));
            return 1;
        }
        const unsigned long pages_now = SampledPages(child);
        if (pages_now > peak)
        {
            peak = pages_now;
        }
        usleep(20000);
    }
    timespec ended{};
    clock_gettime(CLOCK_MONOTONIC, &ended);
    fprintf(stderr, "withpages: %ld ms, peak %lu pages\n",
            static_cast<long>((ended.tv_sec - started.tv_sec) * 1000 +
                              (ended.tv_nsec - started.tv_nsec) / 1000000),
            peak);
    if (WIFEXITED(status))
    {
        return WEXITSTATUS(status);
    }
    fprintf(stderr, "withpages: %s ended by signal %d\n", argv[2], WTERMSIG(status));
    return 128 + WTERMSIG(status);
}
