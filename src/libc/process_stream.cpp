#include <errno.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

namespace
{

constexpr int MaxStreams = 32;

struct PipeStream
{
    FILE* stream;
    pid_t pid;
};

PipeStream g_streams[MaxStreams];

} // namespace

FILE* popen(const char* command, const char* mode)
{
    const bool reading = mode != nullptr && mode[0] == 'r';
    if (command == nullptr || mode == nullptr || (!reading && mode[0] != 'w'))
    {
        errno = EINVAL;
        return nullptr;
    }
    int slot = 0;
    while (slot < MaxStreams && g_streams[slot].stream != nullptr)
    {
        ++slot;
    }
    if (slot == MaxStreams)
    {
        errno = EMFILE;
        return nullptr;
    }
    int ends[2];
    if (pipe(ends) != 0)
    {
        return nullptr;
    }
    const int mine = reading ? ends[0] : ends[1];
    const int theirs = reading ? ends[1] : ends[0];
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, theirs, reading ? 1 : 0);
    posix_spawn_file_actions_addclose(&actions, mine);
    posix_spawn_file_actions_addclose(&actions, theirs);
    char* const arguments[] = {const_cast<char*>("sh"), const_cast<char*>("-c"),
                               const_cast<char*>(command), nullptr};
    pid_t pid = 0;
    const int status = posix_spawnp(&pid, "sh", &actions, nullptr, arguments, environ);
    posix_spawn_file_actions_destroy(&actions);
    close(theirs);
    if (status != 0)
    {
        close(mine);
        errno = status;
        return nullptr;
    }
    FILE* stream = fdopen(mine, reading ? "r" : "w");
    if (stream == nullptr)
    {
        close(mine);
        waitpid(pid, nullptr, 0);
        return nullptr;
    }
    g_streams[slot] = {stream, pid};
    return stream;
}

int pclose(FILE* stream)
{
    for (PipeStream& entry : g_streams)
    {
        if (entry.stream != stream || stream == nullptr)
        {
            continue;
        }
        const pid_t pid = entry.pid;
        entry.stream = nullptr;
        fclose(stream);
        int status = 0;
        while (waitpid(pid, &status, 0) < 0)
        {
            if (errno != EINTR)
            {
                return -1;
            }
        }
        return status;
    }
    errno = EINVAL;
    return -1;
}

int system(const char* command)
{
    if (command == nullptr)
    {
        return 1;
    }
    char* const arguments[] = {const_cast<char*>("sh"), const_cast<char*>("-c"),
                               const_cast<char*>(command), nullptr};
    pid_t pid = 0;
    const int error = posix_spawnp(&pid, "sh", nullptr, nullptr, arguments, environ);
    if (error != 0)
    {
        return 127 << 8;
    }
    int status = 0;
    while (waitpid(pid, &status, 0) < 0)
    {
        if (errno != EINTR)
        {
            return -1;
        }
    }
    return status;
}
