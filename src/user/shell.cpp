#include "command_line.h"
#include "line_editor.h"
#include "raw_terminal.h"
#include "window_size.h"

#include <errno.h>
#include <fcntl.h>
#include <featheros.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/reboot.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

using namespace FeatherOS::User;

namespace
{

constexpr size_t MaximumWords = MaximumArgumentCount;

constexpr size_t MaximumRedirects = 4;
constexpr size_t MaximumStages = 4;
constexpr size_t MaximumPipelineWords = MaximumStages * MaximumWords;
constexpr size_t MaximumJobs = 8;

// Opens the files the redirections name, close-on-exec so only the copies the file actions make
// reach the child. Returns false after reporting a file that cannot be opened.
bool PrepareRedirects(const Redirect* redirects, size_t count, int* opened,
                      posix_spawn_file_actions_t* actions)
{
    for (size_t index = 0; index < count; ++index)
    {
        opened[index] = -1;
    }
    for (size_t index = 0; index < count; ++index)
    {
        const Redirect& redirect = redirects[index];
        if (redirect.kind == RedirectKind::ErrorToOutput)
        {
            posix_spawn_file_actions_adddup2(actions, STDOUT_FILENO, STDERR_FILENO);
            continue;
        }
        const int flags = redirect.kind == RedirectKind::Input    ? O_RDONLY
                          : redirect.kind == RedirectKind::Append ? O_WRONLY | O_CREAT | O_APPEND
                                                                  : O_WRONLY | O_CREAT | O_TRUNC;
        opened[index] = open(redirect.path, flags | O_CLOEXEC, 0666);
        if (opened[index] < 0)
        {
            printf("shell: %s: %s\n", redirect.path, strerror(errno));
            return false;
        }
        const int target = redirect.kind == RedirectKind::Input   ? STDIN_FILENO
                           : redirect.kind == RedirectKind::Error ? STDERR_FILENO
                                                                  : STDOUT_FILENO;
        posix_spawn_file_actions_adddup2(actions, opened[index], target);
    }
    return true;
}

void CloseRedirects(const int* opened, size_t count)
{
    for (size_t index = 0; index < count; ++index)
    {
        if (opened[index] >= 0)
        {
            close(opened[index]);
        }
    }
}

// The program name in /proc/<pid>/status, or "?" once the process is gone.
void ProcessName(pid_t process, char* name, size_t size)
{
    snprintf(name, size, "?");
    char path[32];
    snprintf(path, sizeof(path), "/proc/%d/status", process);
    FILE* status = fopen(path, "r");
    if (status == nullptr)
    {
        return;
    }
    char line[64];
    if (fgets(line, sizeof(line), status) != nullptr && strncmp(line, "Name:\t", 6) == 0)
    {
        snprintf(name, size, "%.*s", static_cast<int>(strcspn(line + 6, "\n")), line + 6);
    }
    fclose(status);
}

// Says who took the console, if someone did, since a shell that cannot read has to exit and
// the reason would otherwise be lost.
void ReportReadFailure(int error)
{
    const pid_t owner = tcgetpgrp(STDIN_FILENO);
    if (error == EIO && owner > 0 && owner != getpgrp())
    {
        char name[40];
        ProcessName(owner, name, sizeof(name));
        printf("shell: lost the console to process group %d (%s): %s\n", owner, name,
               strerror(error));
        return;
    }
    printf("shell: could not read input: %s\n", strerror(error));
}

// Edits the line in raw mode, with history, when standard input is the console; otherwise the
// kernel edits it. Ctrl+C discards the line and asks again; Ctrl+Z stops a shell that another
// one started, which keeps the line.
bool ReadCommandLine(const char* prompt, char* line, size_t size, LineHistory* history)
{
    fflush(stdout);
    RawTerminal terminal;
    if (!terminal.Enter(true))
    {
        return featheros_read_line(prompt, line, size) >= 0;
    }
    WindowSizeChanged();
    size_t columns = ReadWindowSize().columns;
    LineEditor editor;
    editor.Begin(prompt, columns, history);
    for (;;)
    {
        if (WindowSizeChanged())
        {
            columns = ReadWindowSize().columns;
            editor.Resize(columns);
        }
        write(STDOUT_FILENO, editor.Output(), editor.OutputLength());
        editor.ClearOutput();
        KeyPress press;
        bool pressed = false;
        if (!terminal.ReadKeyWithin(0, &press, &pressed))
        {
            if (errno == EINTR)
            {
                continue;
            }
            const int error = errno;
            terminal.Leave();
            errno = error;
            return false;
        }
        if (!pressed)
        {
            editor.Redraw();
            continue;
        }
        // A session leader's group is orphaned, so nothing could stop it or continue it.
        if (press.key == Key::Control && press.character == 'z' && getsid(0) == getpid())
        {
            continue;
        }
        const LineEditor::Status status = editor.Press(press);
        if (status == LineEditor::Status::Accepted)
        {
            write(STDOUT_FILENO, editor.Output(), editor.OutputLength());
            terminal.Leave();
            snprintf(line, size, "%s", editor.Line());
            return true;
        }
        if (status == LineEditor::Status::Cancelled)
        {
            write(STDOUT_FILENO, editor.Output(), editor.OutputLength());
            editor.Begin(prompt, columns, history);
        }
        if (status == LineEditor::Status::Suspended)
        {
            write(STDOUT_FILENO, editor.Output(), editor.OutputLength());
            editor.ClearOutput();
            terminal.Suspend();
            editor.Redraw();
        }
    }
}

void IgnoreInterrupt(int) {}

// The settings the shell runs programs with, put back when a job stops.
termios shell_settings;
bool has_shell_settings = false;

// Silent for Ctrl+C and for a pipeline's writer whose reader left, as in other shells.
void ReportStatus(int status)
{
    if (WIFSIGNALED(status))
    {
        const int signal_number = WTERMSIG(status);
        if (signal_number == SIGSEGV)
        {
            puts("shell: program terminated by a CPU exception");
        }
        else if (signal_number != SIGINT && signal_number != SIGPIPE)
        {
            printf("shell: %s\n", strsignal(signal_number));
        }
    }
    else if (WEXITSTATUS(status) != 0)
    {
        printf("exit status %d\n", WEXITSTATUS(status));
    }
}

// Starts one command with input and output (-1 for the shell's own) and then its own
// redirections, which win, as in other shells. It joins group, or leads a new one for 0.
// Returns the child, or 0 after saying why not.
pid_t StartStage(const Stage& stage, int input, int output, pid_t group, bool background)
{
    char** words = stage.words;
    size_t count = stage.count;
    Redirect redirects[MaximumRedirects];
    size_t redirect_count = 0;
    const RedirectResult redirected =
        ExtractRedirects(words, stage.quoted, &count, redirects, MaximumRedirects, &redirect_count);
    if (redirected != RedirectResult::Done || count == 0)
    {
        puts(redirected == RedirectResult::TooMany ? "shell: too many redirections"
                                                   : "shell: a redirection needs a file name");
        return 0;
    }
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    if (input >= 0)
    {
        posix_spawn_file_actions_adddup2(&actions, input, STDIN_FILENO);
    }
    if (output >= 0)
    {
        posix_spawn_file_actions_adddup2(&actions, output, STDOUT_FILENO);
    }
    int opened[MaximumRedirects];
    if (!PrepareRedirects(redirects, redirect_count, opened, &actions))
    {
        CloseRedirects(opened, redirect_count);
        return 0;
    }
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    posix_spawnattr_setflags(
        &attributes,
        static_cast<short>(POSIX_SPAWN_SETPGROUP | (background ? POSIX_SPAWN_BACKGROUND : 0)));
    posix_spawnattr_setpgroup(&attributes, group);
    pid_t child = 0;
    // Programs inherit the shell's environment, which init set up.
    const int error = posix_spawnp(&child, words[0], &actions, &attributes, words, environ);
    CloseRedirects(opened, redirect_count);
    if (error == ENOENT && strchr(words[0], '/') == nullptr)
    {
        printf("Unknown command: %s\n", words[0]);
    }
    else if (error == E2BIG)
    {
        puts("shell: too many arguments");
    }
    else if (error != 0)
    {
        printf("shell: %s: %s\n", words[0], strerror(error));
    }
    return error == 0 ? child : 0;
}

// A command or pipeline in the background or stopped, until all its processes are reaped.
struct Job
{
    int number;
    pid_t group;
    pid_t members[MaximumStages];
    size_t member_count;
    // The last member's status, which is the job's.
    int status;
    bool stopped;
    // The terminal settings it had when it stopped, given back by fg.
    bool has_settings;
    termios settings;
    // fg and bg without a number take the job used last, as other shells do.
    unsigned last_used;
    char command[MaximumCommandLineLength];
};

Job jobs[MaximumJobs];
unsigned job_clock = 0;

Job* FreeJob()
{
    for (Job& job : jobs)
    {
        if (job.number == 0)
        {
            return &job;
        }
    }
    return nullptr;
}

// The lowest number no other job has, as other shells number them.
int NextJobNumber()
{
    for (int number = 1;; ++number)
    {
        bool taken = false;
        for (const Job& job : jobs)
        {
            taken = taken || job.number == number;
        }
        if (!taken)
        {
            return number;
        }
    }
}

// Reaps what has finished and notes stops and continues; with block, waits until every member
// has finished or one has stopped. True once the job is over.
bool ReapJob(Job& job, bool block)
{
    for (size_t index = 0; index < job.member_count; ++index)
    {
        while (job.members[index] != 0)
        {
            int status = 0;
            const pid_t reaped = waitpid(job.members[index], &status,
                                         (block ? 0 : WNOHANG) | WUNTRACED | WCONTINUED);
            if (reaped < 0 && errno == EINTR)
            {
                continue;
            }
            if (reaped == 0)
            {
                break;
            }
            if (reaped == job.members[index] && WIFSTOPPED(status))
            {
                job.stopped = true;
                if (block)
                {
                    return false;
                }
                continue;
            }
            if (reaped == job.members[index] && WIFCONTINUED(status))
            {
                job.stopped = false;
                continue;
            }
            if (reaped < 0)
            {
                puts("shell: could not wait for program");
            }
            else if (index + 1 == job.member_count)
            {
                job.status = status;
            }
            job.members[index] = 0;
        }
    }
    for (size_t index = 0; index < job.member_count; ++index)
    {
        if (job.members[index] != 0)
        {
            return false;
        }
    }
    return true;
}

void ReportFinishedJob(Job& job)
{
    if (WIFSIGNALED(job.status))
    {
        printf("[%d] %s  %s\n", job.number, strsignal(WTERMSIG(job.status)), job.command);
    }
    else if (WEXITSTATUS(job.status) != 0)
    {
        printf("[%d] Exit %d  %s\n", job.number, WEXITSTATUS(job.status), job.command);
    }
    else
    {
        printf("[%d] Done  %s\n", job.number, job.command);
    }
    job.number = 0;
}

void ReportStoppedJob(const Job& job)
{
    printf("[%d] Stopped  %s\n", job.number, job.command);
}

// Before each prompt, as other shells report finished background jobs.
void ReapJobs()
{
    for (Job& job : jobs)
    {
        const bool was_stopped = job.stopped;
        if (job.number != 0 && ReapJob(job, false))
        {
            ReportFinishedJob(job);
        }
        else if (job.number != 0 && job.stopped && !was_stopped)
        {
            ReportStoppedJob(job);
        }
    }
}

void ListJobs()
{
    ReapJobs();
    for (const Job& job : jobs)
    {
        if (job.number != 0)
        {
            printf("[%d] %s  %s\n", job.number, job.stopped ? "Stopped" : "Running", job.command);
        }
    }
}

// The terminal comes back to the shell when the group's last process is reaped, but a stopped
// job keeps it, so the shell takes it and its own settings back. From the background that
// change would send SIGTTOU, or fail in the shell's orphaned group, unless SIGTTOU is blocked.
void TakeTerminalFrom(Job& job)
{
    sigset_t output_signal;
    sigset_t previous;
    sigemptyset(&output_signal);
    sigaddset(&output_signal, SIGTTOU);
    sigprocmask(SIG_BLOCK, &output_signal, &previous);
    tcsetpgrp(STDIN_FILENO, getpgrp());
    sigprocmask(SIG_SETMASK, &previous, nullptr);
    job.has_settings = has_shell_settings && tcgetattr(STDIN_FILENO, &job.settings) == 0;
    if (has_shell_settings)
    {
        tcsetattr(STDIN_FILENO, TCSANOW, &shell_settings);
    }
}

// Waits for a job in the foreground, which has the terminal, until it is over or stops. A job
// over leaves its slot; a stopped one keeps or takes one, or continues when none is free.
// Returns the job's last wait status.
int WaitInForeground(Job& job)
{
    for (;;)
    {
        if (ReapJob(job, true))
        {
            // The shell gave a stopped job settings of its own, which no exit puts back.
            if (job.has_settings && has_shell_settings)
            {
                tcsetattr(STDIN_FILENO, TCSANOW, &shell_settings);
            }
            ReportStatus(job.status);
            job.number = 0;
            return job.status;
        }
        TakeTerminalFrom(job);
        Job* slot = job.number != 0 ? &job : FreeJob();
        if (slot != nullptr)
        {
            if (slot != &job)
            {
                *slot = job;
                slot->number = NextJobNumber();
            }
            slot->last_used = ++job_clock;
            ReportStoppedJob(*slot);
            return (SIGTSTP << 8) | 0x7F;
        }
        puts("shell: too many jobs to stop another; continuing it");
        if (job.has_settings)
        {
            tcsetattr(STDIN_FILENO, TCSANOW, &job.settings);
        }
        tcsetpgrp(STDIN_FILENO, job.group);
        job.stopped = false;
        kill(-job.group, SIGCONT);
    }
}

// fg and bg take %n or n, or no number for the job used last; bg only looks at stopped jobs.
Job* ChooseJob(const char* name, const char* argument, bool stopped_only)
{
    while (*argument == ' ' || *argument == '%')
    {
        ++argument;
    }
    unsigned long long wanted = 0;
    const bool numbered = *argument != '\0';
    if (numbered && !ParseUnsigned(argument, &wanted))
    {
        printf("usage: %s [job number]\n", name);
        return nullptr;
    }
    Job* chosen = nullptr;
    for (Job& job : jobs)
    {
        const bool matches = numbered ? job.number == static_cast<int>(wanted)
                                      : job.number != 0 && (job.stopped || !stopped_only);
        if (matches && (chosen == nullptr || job.last_used > chosen->last_used))
        {
            chosen = &job;
        }
    }
    if (chosen == nullptr)
    {
        printf("%s: no such job\n", name);
    }
    return chosen;
}

// fg [n]: gives the terminal, and the settings the job stopped with, to job n and continues it.
void ForegroundCommand(const char* argument)
{
    Job* chosen = ChooseJob("fg", argument, false);
    if (chosen == nullptr)
    {
        return;
    }
    puts(chosen->command);
    if (chosen->stopped && chosen->has_settings)
    {
        tcsetattr(STDIN_FILENO, TCSANOW, &chosen->settings);
    }
    if (tcsetpgrp(STDIN_FILENO, chosen->group) != 0 && errno != EINVAL)
    {
        printf("fg: %s\n", strerror(errno));
        return;
    }
    if (chosen->stopped)
    {
        chosen->stopped = false;
        kill(-chosen->group, SIGCONT);
    }
    WaitInForeground(*chosen);
}

// bg [n]: continues stopped job n in the background.
void BackgroundCommand(const char* argument)
{
    Job* chosen = ChooseJob("bg", argument, true);
    if (chosen == nullptr)
    {
        return;
    }
    if (!chosen->stopped)
    {
        printf("bg: job %d is already running\n", chosen->number);
        return;
    }
    chosen->stopped = false;
    chosen->last_used = ++job_clock;
    printf("[%d] %s &\n", chosen->number, chosen->command);
    kill(-chosen->group, SIGCONT);
}

// wait: waits for every running background job; stopped ones would never finish.
void WaitForJobs()
{
    for (Job& job : jobs)
    {
        if (job.number == 0 || job.stopped)
        {
            continue;
        }
        if (ReapJob(job, true))
        {
            ReportFinishedJob(job);
        }
        else
        {
            ReportStoppedJob(job);
        }
    }
}

// Stopped jobs would wait for ever once the shell is gone, so they hang up and continue, as the
// kernel does elsewhere for a group orphaned with stopped members.
void HangUpStoppedJobs()
{
    for (const Job& job : jobs)
    {
        if (job.number != 0 && job.stopped)
        {
            kill(-job.group, SIGHUP);
            kill(-job.group, SIGCONT);
        }
    }
}

// kill %n names job n's process group, as in other shells; the kill program gets -group.
// Other commands keep %n as it is.
bool ExpandJobReferences(char** words, const bool* quoted, size_t count, char (*storage)[24])
{
    if (count == 0 || strcmp(words[0], "kill") != 0)
    {
        return true;
    }
    for (size_t index = 1; index < count; ++index)
    {
        unsigned long long number = 0;
        if (quoted[index] || words[index][0] != '%' || !ParseUnsigned(words[index] + 1, &number))
        {
            continue;
        }
        const Job* found = nullptr;
        for (const Job& job : jobs)
        {
            found = job.number != 0 && job.number == static_cast<int>(number) ? &job : found;
        }
        if (found == nullptr)
        {
            printf("kill: %s: no such job\n", words[index]);
            return false;
        }
        snprintf(storage[index], sizeof(storage[index]), "-%d", found->group);
        words[index] = storage[index];
    }
    return true;
}

// Runs one command, or a pipeline of up to MaximumStages, as one process group, so Ctrl+C or
// Ctrl+Z reaches all of it. The shell waits for it unless it ends in &, or until it stops. The
// shell's pipe descriptors are close-on-exec, so each child gets only the ends file actions give
// it, and the reader sees the end of its input once every writer is gone. Returns the last
// command's wait status, or one that says exit status 1 when the command could not start.
int RunCommand(const char* line)
{
    constexpr int NotStarted = 1 << 8;
    char separated[2 * MaximumCommandLineLength];
    char* words[MaximumPipelineWords + 1];
    bool quoted[MaximumPipelineWords];
    size_t count = 0;
    if (!SeparatePipes(line, separated, sizeof(separated)))
    {
        puts("shell: command too long");
        return NotStarted;
    }
    const SplitResult split =
        SplitCommandLine(separated, words, MaximumPipelineWords + 1, &count, quoted);
    if (split != SplitResult::Done)
    {
        puts(split == SplitResult::UnclosedQuote ? "shell: unclosed quote"
                                                 : "shell: too many arguments");
        return NotStarted;
    }
    static char job_references[MaximumPipelineWords][24];
    if (!ExpandJobReferences(words, quoted, count, job_references))
    {
        return NotStarted;
    }
    const bool background = TakeBackgroundMarker(words, quoted, &count);
    Job* job = background ? FreeJob() : nullptr;
    if (background && job == nullptr)
    {
        puts("shell: too many background jobs");
        return NotStarted;
    }
    Stage stages[MaximumStages];
    size_t stage_count = 0;
    const PipelineResult pipeline =
        SplitPipeline(words, quoted, count, stages, MaximumStages, &stage_count);
    if (pipeline != PipelineResult::Done)
    {
        puts(pipeline == PipelineResult::EmptyStage ? "shell: a pipeline has an empty command"
                                                    : "shell: at most 4 commands in a pipeline");
        return NotStarted;
    }
    int pipes[MaximumStages - 1][2];
    for (size_t index = 0; index + 1 < stage_count; ++index)
    {
        if (pipe2(pipes[index], O_CLOEXEC) != 0)
        {
            puts("shell: cannot create a pipe");
            for (size_t created = 0; created < index; ++created)
            {
                close(pipes[created][0]);
                close(pipes[created][1]);
            }
            return NotStarted;
        }
    }
    // The first command leads the group, and the rest join it.
    pid_t children[MaximumStages] = {};
    size_t started = 0;
    for (; started < stage_count; ++started)
    {
        const int input = started > 0 ? pipes[started - 1][0] : -1;
        const int output = started + 1 < stage_count ? pipes[started][1] : -1;
        children[started] = StartStage(stages[started], input, output, children[0], background);
        if (children[started] == 0)
        {
            break;
        }
    }
    for (size_t index = 0; index + 1 < stage_count; ++index)
    {
        close(pipes[index][0]);
        close(pipes[index][1]);
    }
    if (started == 0)
    {
        return NotStarted;
    }
    Job foreground = {};
    Job* started_job = background ? job : &foreground;
    *started_job = {};
    started_job->group = children[0];
    started_job->member_count = started;
    for (size_t index = 0; index < started; ++index)
    {
        started_job->members[index] = children[index];
    }
    snprintf(started_job->command, sizeof(started_job->command), "%s", line);
    if (background)
    {
        job->number = NextJobNumber();
        job->last_used = ++job_clock;
        printf("[%d] %d\n", job->number, children[0]);
        return 0;
    }
    // As in other shells, the last command's status is the pipeline's.
    const int status = WaitInForeground(foreground);
    return started == stage_count ? status : NotStarted;
}

// A built-in, because the limit must change the shell's own, which its commands inherit.
void LimitCommand(const char* arguments)
{
    char text[64];
    snprintf(text, sizeof(text), "%s", arguments);
    char* option = strtok(text, " ");
    char* value = option == nullptr ? nullptr : strtok(nullptr, " ");
    const bool hard = option != nullptr && strcmp(option, "-Hn") == 0;
    const bool valid =
        option != nullptr && (hard || strcmp(option, "-n") == 0) && strtok(nullptr, " ") == nullptr;
    if (!valid)
    {
        puts("usage: ulimit -n [limit], ulimit -Hn [limit]");
        return;
    }
    rlimit limits = {};
    if (getrlimit(RLIMIT_NOFILE, &limits) != 0)
    {
        printf("ulimit: %s\n", strerror(errno));
        return;
    }
    if (value == nullptr)
    {
        printf("%lu\n", hard ? limits.rlim_max : limits.rlim_cur);
        return;
    }
    char* end = nullptr;
    const unsigned long wanted = strtoul(value, &end, 10);
    if (*value == '-' || end == value || *end != '\0')
    {
        puts("ulimit: invalid number");
        return;
    }
    (hard ? limits.rlim_max : limits.rlim_cur) = wanted;
    if (!hard && wanted > limits.rlim_max)
    {
        limits.rlim_max = wanted;
    }
    if (setrlimit(RLIMIT_NOFILE, &limits) != 0)
    {
        printf("ulimit: %s\n", strerror(errno));
    }
}

// A built-in, because only the shell's own working directory should change. One pair of double
// quotes around the directory is dropped, as program arguments drop theirs.
void ChangeDirectoryCommand(const char* argument)
{
    while (*argument == ' ')
    {
        ++argument;
    }
    char path[MaximumPathLength];
    size_t length = 0;
    for (const char* character = argument; *character != '\0' && length < sizeof(path) - 1;
         ++character)
    {
        if (*character != '"')
        {
            path[length++] = *character;
        }
    }
    while (length > 0 && path[length - 1] == ' ')
    {
        --length;
    }
    path[length] = '\0';
    const char* target = length == 0 ? getenv("HOME") : path;
    if (target == nullptr)
    {
        puts("cd: HOME not set");
        return;
    }
    if (chdir(target) != 0)
    {
        printf("cd: %s: no such directory\n", target);
    }
}

} // namespace

constexpr char Help[] =
    "usage: shell [-c command]\n"
    "Runs programs and waits for each one: a name is looked up in the directories\n"
    "of PATH, and a name with a / is a file. Type help for the commands;\n"
    "Ctrl+C stops the running command. The prompt shows the working directory,\n"
    "which cd changes (cd alone goes to $HOME) and programs inherit. A command's\n"
    "input and output can be redirected: < file, > file, >> file, 2> file, 2>&1;\n"
    "a | b connects one command's output to the next one's input, and a trailing &\n"
    "runs a command in the background. Ctrl+Z stops the running command: jobs\n"
    "lists background and stopped jobs, fg [n] brings one back, bg [n] continues\n"
    "one in the background, and wait waits for all running ones. kill %n signals\n"
    "job n. The arrow keys, Home,\n"
    "End and Delete edit the line, Up and Down recall earlier lines, and history\n"
    "lists them. With -c, the shell runs one command and exits with its status.";

int main(int argc, char** argv)
{
    if (HelpRequested(argc, argv))
    {
        puts(Help);
        return 0;
    }
    has_shell_settings = tcgetattr(STDIN_FILENO, &shell_settings) == 0;
    if (argc > 1)
    {
        if (argc != 3 || strcmp(argv[1], "-c") != 0)
        {
            puts("usage: shell [-c command]");
            return 1;
        }
        const int status = RunCommand(argv[2]);
        HangUpStoppedJobs();
        return WIFSIGNALED(status)  ? 128 + WTERMSIG(status)
               : WIFSTOPPED(status) ? 128 + WSTOPSIG(status)
                                    : WEXITSTATUS(status);
    }
    puts("FeatherOS shell. Type 'help' for commands.");
    if (getsid(0) != getpid())
    {
        // Run by `desktop` as its text shell, not as a console's session leader, which the kernel
        // never interrupts: Ctrl+C in a command of the shell's own (`wait`) must not end it. A
        // handler, not SIG_IGN, so that what it starts has the default again.
        struct sigaction action = {};
        action.sa_handler = IgnoreInterrupt;
        sigaction(SIGINT, &action, nullptr);
    }
    WatchWindowSize();
    char line[MaximumCommandLineLength];
    LineHistory history;
    // "<working directory>> ", such as "/home/docs> ".
    char prompt[MaximumPromptLength + 1];
    for (;;)
    {
        if (getcwd(prompt, MaximumPathLength) == nullptr)
        {
            prompt[0] = '\0';
        }
        strcat(prompt, "> ");
        ReapJobs();
        if (!ReadCommandLine(prompt, line, sizeof(line), &history))
        {
            ReportReadFailure(errno);
            HangUpStoppedJobs();
            return 1;
        }
        char* command = line;
        while (*command == ' ')
        {
            ++command;
        }
        if (*command == '\0')
        {
            continue;
        }
        if (strcmp(command, "cd") == 0 || strncmp(command, "cd ", 3) == 0)
        {
            ChangeDirectoryCommand(command + 2);
            continue;
        }
        if (strcmp(command, "ulimit") == 0 || strncmp(command, "ulimit ", 7) == 0)
        {
            LimitCommand(command + 6);
            continue;
        }
        if (strcmp(command, "shutdown") == 0 || strcmp(command, "reboot") == 0)
        {
            // Returns only if the kernel refuses.
            reboot(command[0] == 's' ? RB_POWER_OFF : RB_AUTOBOOT);
            printf("%s: not permitted\n", command);
            continue;
        }
        if (strcmp(command, "exit") == 0)
        {
            HangUpStoppedJobs();
            // init restarts the console service.
            return 0;
        }
        if (strcmp(command, "pwd") == 0)
        {
            char directory[MaximumPathLength];
            puts(getcwd(directory, sizeof(directory)) == nullptr ? "?" : directory);
            continue;
        }
        if (strcmp(command, "jobs") == 0)
        {
            ListJobs();
            continue;
        }
        if (strcmp(command, "history") == 0)
        {
            for (size_t age = history.Count(); age > 0; --age)
            {
                printf("%5zu  %s\n", history.Count() - age + 1, history.Entry(age - 1));
            }
            continue;
        }
        if (strcmp(command, "fg") == 0 || strncmp(command, "fg ", 3) == 0)
        {
            ForegroundCommand(command + 2);
            continue;
        }
        if (strcmp(command, "bg") == 0 || strncmp(command, "bg ", 3) == 0)
        {
            BackgroundCommand(command + 2);
            continue;
        }
        if (strcmp(command, "wait") == 0)
        {
            WaitForJobs();
            continue;
        }
        if (strcmp(command, "help") == 0)
        {
            puts("Commands: calc [expression], date, echo <words...>, fanout <n>, "
                 "aslr, hardening, memtest [overflow|exhaust|map|object], shmtest <check>, "
                 "shutdownrace <poweroff|restart>, "
                 "unixtest <check>, primes <workers> [limit], "
                 "sleep <seconds>, sleeptest [--quick], threads <threads> [limit], upper, uptime, "
                 "filetest, fptest, "
                 "libctest, cxxtest, ls, cat <file>, write [-a] "
                 "<file> <text>, "
                 "rm <file>, cp <source> <target>, mv <source> <target>, touch <file>, head, tail, "
                 "wc, grep <text>, sort, beep, play, "
                 "mkdir <dir>, rmdir <dir>, ln [-s] <target> <link>, readlink [-f] <path>, "
                 "chmod <mode> <file>, chown <uid>[:<gid>] <file>, id, whoami, passwd [-S] [user], "
                 "useradd [-u uid] [-c name] <name>, sudo [-u user] [-S] <command>, su [user], "
                 "mount [-t type source target], umount <target>, df [path...], eject <disk>, "
                 "sync, lsusb, "
                 "dmesg, hwreport [--save], mousetest "
                 "[count], "
                 "env, kill [-signal] <pid>, ps, keys, clear, "
                 "fbdemo [--keys] [seconds], fbbench [--quick], fontview [name|--card|--check "
                 "path], uicard [--page N], compositor [--dev], desktop [--start id], launch "
                 "[--new] <id>, "
                 "wintest [--title t], "
                 "elements [--still], trash put|list|restore|empty, featherfall "
                 "[--seed N], "
                 "wickdeep [--seed N], "
                 "vi [file], script [-c command] [file], stty, ping [-6] [-c count] <host>, "
                 "host [-4|-6] <name>, net, dhcp, speedtest [-4|-6] [-t s] <url>, "
                 "top [-n "
                 "count], cd [dir], pwd, ulimit -n|-Hn [limit], "
                 "jobs, "
                 "fg [n], bg [n], wait, history, "
                 "exit, "
                 "shutdown, reboot, help");
            puts("Editing: Left, Right, Home, End, Delete; Up and Down recall lines; Ctrl+A and "
                 "Ctrl+E go to the start and end, Ctrl+U, Ctrl+K and Ctrl+W erase, Ctrl+L "
                 "clears the screen, Ctrl+C discards the line. Ctrl+Z stops a running command.");
            puts("Programs are found in PATH (/bin:/sbin:/system:/opt/dev:/opt/bin); run another "
                 "file by "
                 "its path, "
                 "such as ./tool or /tmp/tool.");
            puts("Run <command> --help to see what a command does.");
            continue;
        }
        RunCommand(command);
    }
}
