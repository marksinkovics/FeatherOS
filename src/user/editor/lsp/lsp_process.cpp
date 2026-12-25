#include "lsp_process.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

namespace FeatherOS::Editor::Lsp
{

namespace
{

void Pipe(int descriptors[2])
{
    descriptors[0] = descriptors[1] = -1;
    if (pipe(descriptors) != 0)
    {
        descriptors[0] = descriptors[1] = -1;
    }
}

void CloseDescriptor(int* descriptor)
{
    if (*descriptor >= 0)
    {
        close(*descriptor);
        *descriptor = -1;
    }
}

void NonBlocking(int descriptor)
{
    fcntl(descriptor, F_SETFL, fcntl(descriptor, F_GETFL) | O_NONBLOCK);
}

} // namespace

LspProcess::~LspProcess()
{
    KillChild();
    if (m_child != 0)
    {
        int status = 0;
        waitpid(m_child, &status, WNOHANG);
    }
    CloseAll();
}

bool LspProcess::Start(const std::vector<std::string>& argv, const std::string& directory,
                       const std::vector<std::string>& environment, std::string* error)
{
    if (m_child != 0 || argv.empty())
    {
        *error = "already running";
        return false;
    }
    int input[2];
    int output[2];
    int errors[2];
    Pipe(input);
    Pipe(output);
    Pipe(errors);
    if (input[0] < 0 || output[0] < 0 || errors[0] < 0)
    {
        *error = strerror(errno);
        for (int* pair : {input, output, errors})
        {
            CloseDescriptor(&pair[0]);
            CloseDescriptor(&pair[1]);
        }
        return false;
    }
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, input[0], STDIN_FILENO);
    posix_spawn_file_actions_adddup2(&actions, output[1], STDOUT_FILENO);
    posix_spawn_file_actions_adddup2(&actions, errors[1], STDERR_FILENO);
    for (int* pair : {input, output, errors})
    {
        posix_spawn_file_actions_addclose(&actions, pair[0]);
        posix_spawn_file_actions_addclose(&actions, pair[1]);
    }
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

    // A write to a dead server must come back as EPIPE, not end the editor.
    signal(SIGPIPE, SIG_IGN);
    char previous[1024];
    const bool moved = !directory.empty() && getcwd(previous, sizeof(previous)) != nullptr &&
                       chdir(directory.c_str()) == 0;
    pid_t child = 0;
    const int failure = posix_spawn(&child, argv[0].c_str(), &actions, nullptr, pointers.data(),
                                    environment.empty() ? environ : variables.data());
    if (moved && chdir(previous) != 0)
    {
        chdir("/");
    }
    posix_spawn_file_actions_destroy(&actions);
    close(input[0]);
    close(output[1]);
    close(errors[1]);
    if (failure != 0)
    {
        close(input[1]);
        close(output[0]);
        close(errors[0]);
        *error = argv[0] + ": " + strerror(failure);
        return false;
    }
    NonBlocking(input[1]);
    NonBlocking(output[0]);
    NonBlocking(errors[0]);
    m_input = input[1];
    m_output = output[0];
    m_errors = errors[0];
    m_child = child;
    m_status = -1;
    m_close_input = false;
    m_queue.clear();
    m_received.clear();
    m_log.clear();
    return true;
}

void LspProcess::Write(const std::string& bytes)
{
    m_queue += bytes;
    Flush();
}

void LspProcess::Flush()
{
    while (m_input >= 0 && !m_queue.empty())
    {
        const ssize_t count = write(m_input, m_queue.data(), m_queue.size());
        if (count > 0)
        {
            m_queue.erase(0, static_cast<size_t>(count));
            continue;
        }
        if (count < 0 && errno == EINTR)
        {
            continue;
        }
        if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
        {
            return;
        }
        m_queue.clear();
        CloseDescriptor(&m_input);
        return;
    }
    if (m_queue.empty() && m_close_input)
    {
        CloseDescriptor(&m_input);
    }
}

void LspProcess::Read(int descriptor, std::string* into, size_t limit)
{
    if (descriptor < 0)
    {
        return;
    }
    char chunk[4096];
    for (;;)
    {
        const ssize_t count = read(descriptor, chunk, sizeof(chunk));
        if (count <= 0)
        {
            return;
        }
        if (limit == 0 || into->size() < limit)
        {
            into->append(chunk, static_cast<size_t>(count));
        }
    }
}

bool LspProcess::Pump()
{
    if (m_child == 0)
    {
        return false;
    }
    Flush();
    Read(m_output, &m_received, 0);
    Read(m_errors, &m_log, LogLimit);
    int status = 0;
    const pid_t done = waitpid(m_child, &status, WNOHANG);
    if (done == 0)
    {
        return true;
    }
    Read(m_output, &m_received, 0);
    Read(m_errors, &m_log, LogLimit);
    m_status = done > 0 && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    m_child = 0;
    CloseAll();
    return false;
}

std::string LspProcess::TakeOutput()
{
    std::string taken;
    taken.swap(m_received);
    return taken;
}

const std::string& LspProcess::Log() const
{
    return m_log;
}

void LspProcess::CloseInput()
{
    m_close_input = true;
    Flush();
}

bool LspProcess::Running() const
{
    return m_child != 0;
}

int LspProcess::ExitStatus() const
{
    return m_status;
}

void LspProcess::KillChild()
{
    if (m_child != 0)
    {
        kill(m_child, SIGKILL);
    }
}

// The launcher dies by SIGKILL without passing it on; the server then ends on the closed input.
void LspProcess::Kill()
{
    KillChild();
    CloseDescriptor(&m_input);
}

void LspProcess::CloseAll()
{
    CloseDescriptor(&m_input);
    CloseDescriptor(&m_output);
    CloseDescriptor(&m_errors);
}

} // namespace FeatherOS::Editor::Lsp
