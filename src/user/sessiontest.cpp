#include "command_line.h"
#include "process_table.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

constexpr char Help[] =
    "usage: sessiontest\n"
    "The desktop session's test service, started as uid 0 from /etc/init.d. It reads command "
    "lines\n"
    "from /dev/tty1 (the serial console, which nobody else reads while the desktop runs) and "
    "prints\n"
    "'sessiontest: ...' lines: 'ps' lists the processes, 'kill NAME' ends every process of that\n"
    "name with SIGKILL, 'cat PATH' prints a file, 'unread' prints the bytes of lines that were no\n"
    "command, 'echo TEXT' prints TEXT, and 'mounttest' runs /system/mounttest.";

namespace
{

constexpr char TerminalPath[] = "/dev/tty1";
constexpr size_t LineCapacity = 256;
constexpr size_t FileChunk = 256;

unsigned long long stray_bytes = 0;

void Pause(long milliseconds)
{
    timespec wait = {milliseconds / 1000, (milliseconds % 1000) * 1000000};
    nanosleep(&wait, nullptr);
}

// -1 when the process is gone.
long UidOf(unsigned long long pid)
{
    char path[48];
    snprintf(path, sizeof(path), "/proc/%llu/status", pid);
    FILE* file = fopen(path, "r");
    if (file == nullptr)
    {
        return -1;
    }
    long uid = -1;
    char line[160];
    while (uid < 0 && fgets(line, sizeof(line), file) != nullptr)
    {
        if (strncmp(line, "Uid:", 4) == 0)
        {
            uid = strtol(line + 4, nullptr, 10);
        }
    }
    fclose(file);
    return uid;
}

void ListProcesses()
{
    FeatherOS::User::ProcessInfo table[FeatherOS::User::MaximumListedProcesses];
    const size_t count =
        FeatherOS::User::ReadProcessTable(table, FeatherOS::User::MaximumListedProcesses);
    for (size_t index = 0; index < count; ++index)
    {
        printf("sessiontest: process %llu %s uid %ld\n", table[index].pid, table[index].name,
               UidOf(table[index].pid));
    }
    printf("sessiontest: ps done %zu\n", count);
}

void KillByName(const char* name)
{
    FeatherOS::User::ProcessInfo table[FeatherOS::User::MaximumListedProcesses];
    const size_t count =
        FeatherOS::User::ReadProcessTable(table, FeatherOS::User::MaximumListedProcesses);
    size_t killed = 0;
    for (size_t index = 0; index < count; ++index)
    {
        if (strcmp(table[index].name, name) == 0 &&
            kill(static_cast<pid_t>(table[index].pid), SIGKILL) == 0)
        {
            printf("sessiontest: killed %s %llu\n", name, table[index].pid);
            ++killed;
        }
    }
    if (killed == 0)
    {
        printf("sessiontest: kill %s: none\n", name);
    }
}

void PrintFile(const char* path)
{
    const int descriptor = open(path, O_RDONLY);
    if (descriptor < 0)
    {
        printf("sessiontest: cat %s: %s\n", path, strerror(errno));
        return;
    }
    printf("sessiontest: cat %s begin\n", path);
    char chunk[FileChunk];
    for (;;)
    {
        const ssize_t length = read(descriptor, chunk, sizeof(chunk));
        if (length <= 0)
        {
            break;
        }
        fwrite(chunk, 1, static_cast<size_t>(length), stdout);
    }
    close(descriptor);
    printf("\nsessiontest: cat %s end\n", path);
}

// Security T26 (SESSION_PART=mount): the test runs as this service's uid 0.
void RunMountTest()
{
    pid_t child = 0;
    char program[] = "/system/mounttest";
    char* const arguments[] = {program, nullptr};
    int status = 0;
    if (posix_spawn(&child, program, nullptr, nullptr, arguments, nullptr) != 0 ||
        waitpid(child, &status, 0) != child)
    {
        printf("mounttest: FAIL could not run\n");
    }
}

void Run(char* line)
{
    const char* argument = "";
    if (char* space = strchr(line, ' '))
    {
        *space = '\0';
        argument = space + 1;
    }
    if (strcmp(line, "ps") == 0)
    {
        ListProcesses();
    }
    else if (strcmp(line, "kill") == 0 && *argument != '\0')
    {
        KillByName(argument);
    }
    else if (strcmp(line, "cat") == 0 && *argument != '\0')
    {
        PrintFile(argument);
    }
    else if (strcmp(line, "mounttest") == 0)
    {
        RunMountTest();
    }
    else if (strcmp(line, "unread") == 0)
    {
        printf("sessiontest: unread %llu\n", stray_bytes);
    }
    else if (strcmp(line, "echo") == 0)
    {
        printf("sessiontest: echo %s\n", argument);
    }
    else
    {
        stray_bytes += strlen(line) + (*argument != '\0' ? strlen(argument) + 1 : 0) + 1;
    }
    fflush(stdout);
}

} // namespace

int main(int argc, char** argv)
{
    if (FeatherOS::User::HelpRequested(argc, argv))
    {
        puts(Help);
        return 0;
    }
    int terminal = -1;
    bool ready = false;
    char line[LineCapacity];
    size_t length = 0;
    for (;;)
    {
        if (terminal < 0)
        {
            terminal = open(TerminalPath, O_RDONLY | O_NOCTTY);
            if (terminal < 0)
            {
                Pause(200);
                continue;
            }
            if (!ready)
            {
                printf("sessiontest: ready\n");
                fflush(stdout);
                ready = true;
            }
        }
        char byte = 0;
        const ssize_t got = read(terminal, &byte, 1);
        if (got <= 0)
        {
            // The terminal's session leader ending (the desktop) makes the descriptor stale.
            close(terminal);
            terminal = -1;
            Pause(50);
            continue;
        }
        if (byte == '\n' || byte == '\r')
        {
            if (length > 0)
            {
                line[length] = '\0';
                Run(line);
            }
            length = 0;
        }
        else if (length + 1 < sizeof(line))
        {
            line[length++] = byte;
        }
    }
}
