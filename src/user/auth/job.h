#ifndef FEATHEROS_USER_AUTH_JOB_H
#define FEATHEROS_USER_AUTH_JOB_H

#include <sys/types.h>

// How `sudo` and `su` wait for what they run, as one job with it (docs/design/security.md 5.9):
// the terminal's keys reach both.
namespace FeatherOS::User::Auth
{

// Gives SIGINT, SIGQUIT and the terminal's stop signals a handler that does nothing. Not SIG_IGN:
// an ignored signal would stay ignored in the command. Call before the spawn. A caught stop signal
// leaves the stopping to the command, which this process then follows.
void CatchJobSignals();

struct JobCalls
{
    pid_t (*wait)(pid_t child, int* status, int options);
    // Stops the caller; returns once it is continued.
    void (*stop_self)();
    void (*resume)(pid_t child);
};

extern const JobCalls SystemJobCalls;

// Waits until the command is over: when it stops, stops the caller too, and continues it once the
// caller is continued. False if the wait failed, with errno from it.
bool WaitForCommand(pid_t child, const JobCalls& calls, int* status);

// Ends the caller as the command ended: by its signal, or returns its exit status for main.
int EndAs(int status);

} // namespace FeatherOS::User::Auth

#endif
