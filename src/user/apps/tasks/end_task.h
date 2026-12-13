#ifndef FEATHEROS_USER_APPS_TASKS_END_TASK_H
#define FEATHEROS_USER_APPS_TASKS_END_TASK_H

#include "user/apps/tasks/model.h"

#include <stdint.h>

#include <string>

namespace FeatherOS::TasksApp
{

// Design M44 D34: SIGTERM, and SIGKILL if the process is still there this long after.
constexpr uint32_t KillAfterMs = 2000;
constexpr uint64_t InitPid = 1;

struct EndDecision
{
    bool allowed = false;
    // Why not, in a sentence for the foot of the window; empty when allowed.
    std::string reason;
};

// `row` is null for no selection. Process 1 and the file portal are never ended, and a process of
// another user is only listed (the kernel would refuse it too, but the button says so first).
EndDecision DecideEnd(const Row* row, uint64_t own_user);

std::string QuestionTitle(const std::string& name);
std::string QuestionBody();
// What a failed signal says, as a sentence; `error` is an errno.
std::string SignalFailure(const std::string& name, int error);
std::string Ending(const std::string& name);

} // namespace FeatherOS::TasksApp

#endif
