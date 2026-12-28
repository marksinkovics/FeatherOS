#include "process_run.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

namespace FeatherOS::Editor
{

namespace
{

// posix_spawnp searches the PATH of this process, not the one passed for the child.
std::string FindProgram(const std::string& name, const std::vector<std::string>& environment)
{
    if (name.find('/') != std::string::npos)
    {
        return name;
    }
    for (const std::string& variable : environment)
    {
        if (variable.compare(0, 5, "PATH=") != 0)
        {
            continue;
        }
        size_t start = 5;
        while (start <= variable.size())
        {
            size_t end = variable.find(':', start);
            end = end == std::string::npos ? variable.size() : end;
            const std::string candidate = variable.substr(start, end - start) + "/" + name;
            if (end > start && access(candidate.c_str(), X_OK) == 0)
            {
                return candidate;
            }
            start = end + 1;
        }
    }
    return name;
}

} // namespace

std::vector<std::string> ToolEnvironment()
{
    std::vector<std::string> variables;
    bool path = false;
    for (char** entry = environ; *entry != nullptr; ++entry)
    {
        std::string variable = *entry;
        if (variable.rfind("PATH=", 0) == 0)
        {
            path = true;
            if (variable.find("/opt/dev") == std::string::npos)
            {
                variable += ":/opt/dev:/opt/bin";
            }
        }
        variables.push_back(std::move(variable));
    }
    if (!path)
    {
        variables.push_back("PATH=/bin:/sbin:/system:/opt/dev:/opt/bin");
    }
    return variables;
}

ProcessRun::~ProcessRun()
{
    Kill();
    int status = 0;
    if (m_child != 0)
    {
        waitpid(m_child, &status, WNOHANG);
    }
    Close();
}

bool ProcessRun::Start(const std::vector<std::string>& argv, const std::string& directory,
                       const std::vector<std::string>& environment, std::string* error)
{
    if (m_child != 0 || argv.empty())
    {
        *error = "already running";
        return false;
    }
    int output[2];
    if (pipe(output) != 0)
    {
        *error = strerror(errno);
        return false;
    }
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_adddup2(&actions, output[1], STDOUT_FILENO);
    posix_spawn_file_actions_adddup2(&actions, output[1], STDERR_FILENO);
    posix_spawn_file_actions_addclose(&actions, output[0]);
    posix_spawn_file_actions_addclose(&actions, output[1]);
    const std::string program = FindProgram(argv[0], environment);
    std::vector<char*> pointers;
    pointers.reserve(argv.size() + 1);
    for (const std::string& argument : argv)
    {
        pointers.push_back(const_cast<char*>(argument.c_str()));
    }
    pointers.push_back(nullptr);
    std::vector<char*> variables;
    variables.reserve(environment.size() + 1);
    for (const std::string& variable : environment)
    {
        variables.push_back(const_cast<char*>(variable.c_str()));
    }
    variables.push_back(nullptr);

    // The spawn takes the caller's directory; the caller is single-threaded here.
    char previous[1024];
    const bool moved = !directory.empty() && getcwd(previous, sizeof(previous)) != nullptr &&
                       chdir(directory.c_str()) == 0;
    pid_t child = 0;
    const int failure = posix_spawnp(&child, program.c_str(), &actions, nullptr, pointers.data(),
                                     environment.empty() ? environ : variables.data());
    if (moved && chdir(previous) != 0)
    {
        chdir("/");
    }
    posix_spawn_file_actions_destroy(&actions);
    close(output[1]);
    if (failure != 0)
    {
        close(output[0]);
        *error = argv[0] + ": " + strerror(failure);
        return false;
    }
    fcntl(output[0], F_SETFL, fcntl(output[0], F_GETFL) | O_NONBLOCK);
    m_output = output[0];
    m_child = child;
    m_status = -1;
    m_signal = 0;
    return true;
}

void ProcessRun::Drain(std::string* output)
{
    char chunk[1024];
    for (;;)
    {
        const ssize_t count = read(m_output, chunk, sizeof(chunk));
        if (count <= 0)
        {
            return;
        }
        output->append(chunk, static_cast<size_t>(count));
    }
}

bool ProcessRun::Poll(std::string* output)
{
    if (m_child == 0)
    {
        return false;
    }
    Drain(output);
    int status = 0;
    const pid_t done = waitpid(m_child, &status, WNOHANG);
    if (done == 0)
    {
        return true;
    }
    Drain(output);
    m_status = done > 0 && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    m_signal = done > 0 && WIFSIGNALED(status) ? WTERMSIG(status) : 0;
    m_child = 0;
    Close();
    return false;
}

bool ProcessRun::Running() const
{
    return m_child != 0;
}

int ProcessRun::ExitStatus() const
{
    return m_status;
}

int ProcessRun::TermSignal() const
{
    return m_signal;
}

void ProcessRun::Kill()
{
    if (m_child != 0)
    {
        kill(m_child, SIGKILL);
    }
}

void ProcessRun::Close()
{
    if (m_output >= 0)
    {
        close(m_output);
        m_output = -1;
    }
}

} // namespace FeatherOS::Editor
