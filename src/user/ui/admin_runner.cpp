#include "user/ui/admin_runner.h"

#include <algorithm>

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

namespace FeatherOS::UI
{

namespace
{

uint64_t NowMs()
{
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<uint64_t>(now.tv_sec) * 1000 + static_cast<uint64_t>(now.tv_nsec) / 1000000;
}

ssize_t WriteToPipe(void* context, const void* bytes, size_t length)
{
    const int descriptor = *static_cast<int*>(context);
    for (;;)
    {
        const ssize_t count = write(descriptor, bytes, length);
        if (count < 0 && errno == EINTR)
        {
            continue;
        }
        // The command ended without reading: its exit status and output are the answer.
        if (count < 0 && errno == EPIPE)
        {
            return static_cast<ssize_t>(length);
        }
        return count;
    }
}

// A program the caller cannot signal stays a zombie; the wait gives up rather than block.
void KillAndReap(pid_t child)
{
    kill(child, SIGKILL);
    for (int attempt = 0; attempt < 20; ++attempt)
    {
        int status = 0;
        if (waitpid(child, &status, WNOHANG) != 0)
        {
            return;
        }
        usleep(10000);
    }
}

} // namespace

SystemAdminRunner::SystemAdminRunner(uint32_t timeout_ms) : m_timeout_ms(timeout_ms) {}

SystemAdminRunner::~SystemAdminRunner()
{
    Cancel();
}

bool SystemAdminRunner::Start(const std::vector<std::string>& argv,
                              Desktop::Session::PasswordFeed& feed)
{
    int input[2];
    int output[2];
    if (m_child != 0 || argv.empty() || pipe(input) != 0)
    {
        feed.Forget();
        return false;
    }
    if (pipe(output) != 0)
    {
        close(input[0]);
        close(input[1]);
        feed.Forget();
        return false;
    }
    signal(SIGPIPE, SIG_IGN);
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, input[0], STDIN_FILENO);
    posix_spawn_file_actions_adddup2(&actions, output[1], STDOUT_FILENO);
    posix_spawn_file_actions_adddup2(&actions, output[1], STDERR_FILENO);
    for (const int descriptor : {input[0], input[1], output[0], output[1]})
    {
        posix_spawn_file_actions_addclose(&actions, descriptor);
    }
    std::vector<char*> pointers;
    pointers.reserve(argv.size());
    for (const std::string& argument : argv)
    {
        pointers.push_back(const_cast<char*>(argument.c_str()));
    }
    pointers.push_back(nullptr);
    char* const bare_environment[] = {nullptr};
    pid_t child = 0;
    const int error =
        posix_spawn(&child, pointers[0], &actions, nullptr, pointers.data(), bare_environment);
    posix_spawn_file_actions_destroy(&actions);
    close(input[0]);
    close(output[1]);
    if (error != 0)
    {
        close(input[1]);
        close(output[0]);
        feed.Forget();
        return false;
    }
    const bool sent = feed.Send(WriteToPipe, &input[1]);
    close(input[1]);
    fcntl(output[0], F_SETFL, fcntl(output[0], F_GETFL) | O_NONBLOCK);
    m_output = output[0];
    m_child = child;
    m_deadline_ms = NowMs() + m_timeout_ms;
    m_text.clear();
    if (!sent)
    {
        Cancel();
    }
    return sent;
}

void SystemAdminRunner::Drain()
{
    char chunk[256];
    for (;;)
    {
        const ssize_t count = read(m_output, chunk, sizeof(chunk));
        if (count <= 0)
        {
            return;
        }
        const size_t room = m_text.size() < AdminOutputLimit ? AdminOutputLimit - m_text.size() : 0;
        m_text.append(chunk, std::min(static_cast<size_t>(count), room));
    }
}

bool SystemAdminRunner::Finished(int* status, std::string* output)
{
    if (m_child == 0)
    {
        *status = -1;
        output->clear();
        return true;
    }
    Drain();
    int wait_status = 0;
    const pid_t done = waitpid(m_child, &wait_status, WNOHANG);
    if (done == 0 && NowMs() < m_deadline_ms)
    {
        return false;
    }
    if (done == 0)
    {
        KillAndReap(m_child);
        *status = -1;
        output->clear();
    }
    else
    {
        Drain();
        *status = done > 0 && WIFEXITED(wait_status) ? WEXITSTATUS(wait_status) : -1;
        *output = m_text;
    }
    m_child = 0;
    Close();
    return true;
}

void SystemAdminRunner::Cancel()
{
    if (m_child != 0)
    {
        KillAndReap(m_child);
        m_child = 0;
    }
    Close();
}

void SystemAdminRunner::Close()
{
    if (m_output >= 0)
    {
        close(m_output);
        m_output = -1;
    }
    m_text.clear();
}

AdminResult AdminConclude(int status, std::string_view output)
{
    AdminResult result;
    if (status == 0)
    {
        result.ok = true;
        return result;
    }
    while (!output.empty() && result.line.empty())
    {
        const size_t end = output.find('\n');
        std::string_view line = output.substr(0, end);
        output.remove_prefix(end == std::string_view::npos ? output.size() : end + 1);
        for (const char c : line)
        {
            if (c >= ' ' && c <= '~' && result.line.size() < AdminLineLimit)
            {
                result.line.push_back(c);
            }
        }
        while (!result.line.empty() && result.line.back() == ' ')
        {
            result.line.pop_back();
        }
        while (!result.line.empty() && result.line.front() == ' ')
        {
            result.line.erase(0, 1);
        }
    }
    if (result.line.empty())
    {
        result.line = status < 0 ? "The command did not finish." : "The command failed.";
    }
    return result;
}

} // namespace FeatherOS::UI
