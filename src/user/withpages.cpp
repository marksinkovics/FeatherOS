#include <errno.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char** environ;

struct Sample
{
    unsigned long pages = 0;
    unsigned long peak = 0;
    bool zombie = false;
};

static Sample SampleChild(pid_t child)
{
    Sample sample;
    char path[48];
    snprintf(path, sizeof(path), "/proc/%d/status", static_cast<int>(child));
    FILE* file = fopen(path, "r");
    if (file == nullptr)
    {
        return sample;
    }
    unsigned long objects = 0;
    char line[96];
    while (fgets(line, sizeof(line), file) != nullptr)
    {
        if (strncmp(line, "Pages:", 6) == 0)
        {
            sample.pages = strtoul(line + 6, nullptr, 10);
        }
        else if (strncmp(line, "PeakPages:", 10) == 0)
        {
            sample.peak = strtoul(line + 10, nullptr, 10);
        }
        else if (strncmp(line, "ObjectPages:", 12) == 0)
        {
            objects = strtoul(line + 12, nullptr, 10);
        }
        else if (strncmp(line, "State:\tZ", 8) == 0)
        {
            sample.zombie = true;
        }
    }
    fclose(file);
    sample.pages += objects;
    sample.peak += objects;
    return sample;
}

// withpages <pages> <program> [arguments...]: runs a program under a raised page limit (needs the
// Identity right above the default), prints its wall time, the most pages it held at a sample
// (every 20 ms, so a short spike can be missed) and the kernel's high-water mark of its mapped
// pages (read while it is still a zombie), and exits with its status.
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
    unsigned long mark = 0;
    for (;;)
    {
        const Sample now = SampleChild(child);
        if (now.pages > peak)
        {
            peak = now.pages;
        }
        if (now.peak > mark)
        {
            mark = now.peak;
        }
        const pid_t reaped = waitpid(child, &status, now.zombie ? 0 : WNOHANG);
        if (reaped == child)
        {
            break;
        }
        if (reaped < 0)
        {
            fprintf(stderr, "withpages: waitpid: %s\n", strerror(errno));
            return 1;
        }
        usleep(20000);
    }
    timespec ended{};
    clock_gettime(CLOCK_MONOTONIC, &ended);
    fprintf(stderr, "withpages: %ld ms, peak %lu pages, high-water %lu pages\n",
            static_cast<long>((ended.tv_sec - started.tv_sec) * 1000 +
                              (ended.tv_nsec - started.tv_nsec) / 1000000),
            peak, mark);
    if (WIFEXITED(status))
    {
        return WEXITSTATUS(status);
    }
    fprintf(stderr, "withpages: %s ended by signal %d\n", argv[2], WTERMSIG(status));
    return 128 + WTERMSIG(status);
}
