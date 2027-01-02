#include "user/apps/terminal/system_pty.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

namespace FeatherOS::Apps::Terminal
{

namespace
{

constexpr char DefaultShell[] = "/system/shell";
constexpr char TermName[] = "feather";
constexpr int SignalStatus = 128;

} // namespace

SystemPty::~SystemPty()
{
    if (m_master >= 0)
    {
        close(m_master);
    }
    if (m_child > 0 && !m_reaped)
    {
        const int64_t group = m_foreground;
        if (group > 0 && group != m_child)
        {
            kill(static_cast<pid_t>(group), SIGHUP);
        }
        kill(m_child, SIGHUP);
        int status = 0;
        waitpid(m_child, &status, WNOHANG);
    }
}

bool SystemPty::Start(uint32_t rows, uint32_t columns, const char* cwd,
                      const std::vector<std::string>& run)
{
    m_master = posix_openpt(O_RDWR | O_NOCTTY | O_CLOEXEC);
    const char* name = m_master >= 0 && grantpt(m_master) == 0 && unlockpt(m_master) == 0
                           ? ptsname(m_master)
                           : nullptr;
    const int slave = name == nullptr ? -1 : open(name, O_RDWR | O_NOCTTY | O_CLOEXEC);
    if (slave < 0)
    {
        return false;
    }
    SetSize(rows, columns);
    fcntl(m_master, F_SETFL, O_NONBLOCK);
    const bool started = Spawn(slave, cwd, run);
    close(slave);
    return started;
}

int SystemPty::Master() const
{
    return m_master;
}

Pty::Io SystemPty::Read(char* buffer, size_t capacity, size_t* count)
{
    for (;;)
    {
        const ssize_t got = read(m_master, buffer, capacity);
        if (got > 0)
        {
            *count = static_cast<size_t>(got);
            return Io::Done;
        }
        if (got < 0 && errno == EINTR)
        {
            continue;
        }
        return got < 0 && errno == EAGAIN ? Io::WouldBlock : Io::Closed;
    }
}

Pty::Io SystemPty::Write(const char* bytes, size_t length, size_t* count)
{
    for (;;)
    {
        const ssize_t put = write(m_master, bytes, length);
        if (put > 0)
        {
            *count = static_cast<size_t>(put);
            return Io::Done;
        }
        if (put < 0 && errno == EINTR)
        {
            continue;
        }
        return put < 0 && errno == EAGAIN ? Io::WouldBlock : Io::Closed;
    }
}

void SystemPty::SetSize(uint32_t rows, uint32_t columns)
{
    winsize size{};
    size.ws_row = static_cast<unsigned short>(rows);
    size.ws_col = static_cast<unsigned short>(columns);
    tcsetwinsize(m_master, &size);
}

int64_t SystemPty::ForegroundGroup()
{
    const pid_t group = tcgetpgrp(m_master);
    m_foreground = group > 0 ? group : 0;
    return m_foreground;
}

int64_t SystemPty::ShellGroup()
{
    return m_child;
}

std::string SystemPty::ForegroundName()
{
    const int64_t group = ForegroundGroup();
    if (group <= 0)
    {
        return {};
    }
    const std::string path = "/proc/" + std::to_string(group) + "/status";
    const int descriptor = open(path.c_str(), O_RDONLY);
    if (descriptor < 0)
    {
        return {};
    }
    char text[256];
    const ssize_t got = read(descriptor, text, sizeof(text) - 1);
    close(descriptor);
    if (got <= 0)
    {
        return {};
    }
    text[got] = '\0';
    const char* line = strstr(text, "Name:");
    if (line == nullptr)
    {
        return {};
    }
    line += 5;
    while (*line == ' ' || *line == '\t')
    {
        ++line;
    }
    const char* end = line;
    while (*end != '\0' && *end != '\n')
    {
        ++end;
    }
    return std::string(line, static_cast<size_t>(end - line));
}

bool SystemPty::Poll(int* status)
{
    if (m_reaped)
    {
        return false;
    }
    int raw = 0;
    const pid_t done = waitpid(m_child, &raw, WNOHANG);
    if (done == 0)
    {
        return false;
    }
    m_reaped = true;
    if (done < 0)
    {
        *status = 1;
    }
    else
    {
        *status = WIFEXITED(raw) ? WEXITSTATUS(raw) : SignalStatus + WTERMSIG(raw);
    }
    return true;
}

bool SystemPty::Spawn(int slave, const char* cwd, const std::vector<std::string>& run)
{
    const char* shell_variable = getenv("SHELL");
    const std::string shell =
        shell_variable != nullptr && shell_variable[0] == '/' ? shell_variable : DefaultShell;
    const char* home = getenv("HOME");
    // No spawn attribute sets the child's folder: the caller's changes for the spawn and is put
    // back.
    char previous[PATH_MAX];
    const bool restore = getcwd(previous, sizeof(previous)) != nullptr;
    if (cwd != nullptr)
    {
        chdir(cwd);
    }
    else if (home != nullptr && home[0] == '/')
    {
        chdir(home);
    }
    std::vector<std::string> entries;
    for (char** entry = environ; *entry != nullptr; ++entry)
    {
        if (strncmp(*entry, "TERM=", 5) != 0 && strncmp(*entry, "FEATHER_GATE=", 13) != 0)
        {
            entries.push_back(*entry);
        }
    }
    entries.push_back(std::string("TERM=") + TermName);
    std::vector<char*> environment;
    environment.reserve(entries.size());
    for (std::string& entry : entries)
    {
        environment.push_back(entry.data());
    }
    environment.push_back(nullptr);
    std::vector<std::string> words = run.empty() ? std::vector<std::string>{shell} : run;
    std::vector<char*> arguments;
    arguments.reserve(words.size());
    for (std::string& word : words)
    {
        arguments.push_back(word.data());
    }
    arguments.push_back(nullptr);
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, slave, STDIN_FILENO);
    posix_spawn_file_actions_adddup2(&actions, slave, STDOUT_FILENO);
    posix_spawn_file_actions_adddup2(&actions, slave, STDERR_FILENO);
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETSID);
    const int error = posix_spawnp(&m_child, words[0].c_str(), &actions, &attributes,
                                   arguments.data(), environment.data());
    posix_spawn_file_actions_destroy(&actions);
    posix_spawnattr_destroy(&attributes);
    if (restore)
    {
        chdir(previous);
    }
    if (error != 0)
    {
        fprintf(stderr, "terminal: %s: %s\n", shell.c_str(), strerror(error));
    }
    return error == 0;
}

} // namespace FeatherOS::Apps::Terminal
