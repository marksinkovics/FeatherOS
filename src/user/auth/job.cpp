#include "user/auth/job.h"

#include <errno.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

namespace FeatherOS::User::Auth
{

namespace
{

void Nothing(int) {}

pid_t Wait(pid_t child, int* status, int options)
{
    return waitpid(child, status, options);
}

void StopSelf()
{
    raise(SIGSTOP);
}

void Resume(pid_t child)
{
    kill(child, SIGCONT);
}

} // namespace

const JobCalls SystemJobCalls = {Wait, StopSelf, Resume};

void CatchJobSignals()
{
    struct sigaction action = {};
    action.sa_handler = Nothing;
    sigemptyset(&action.sa_mask);
    const int signals[] = {SIGINT, SIGQUIT, SIGTSTP, SIGTTIN, SIGTTOU};
    for (const int signal : signals)
    {
        sigaction(signal, &action, nullptr);
    }
}

bool WaitForCommand(pid_t child, const JobCalls& calls, int* status)
{
    for (;;)
    {
        if (calls.wait(child, status, WUNTRACED) < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }
            return false;
        }
        if (!WIFSTOPPED(*status))
        {
            return true;
        }
        calls.stop_self();
        calls.resume(child);
    }
}

int EndAs(int status)
{
    if (!WIFSIGNALED(status))
    {
        return WEXITSTATUS(status);
    }
    const int number = WTERMSIG(status);
    signal(number, SIG_DFL);
    sigset_t only;
    sigemptyset(&only);
    sigaddset(&only, number);
    sigprocmask(SIG_UNBLOCK, &only, nullptr);
    raise(number);
    return 128 + number;
}

} // namespace FeatherOS::User::Auth
