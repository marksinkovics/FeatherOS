#include "user/ui/error_text.h"
#include "user/apps/tasks/end_task.h"

#include <errno.h>

namespace FeatherOS::TasksApp
{

EndDecision DecideEnd(const Row* row, uint64_t own_user)
{
    EndDecision decision;
    if (row == nullptr)
    {
        decision.reason = "Select a process to end it.";
    }
    else if (row->pid == InitPid)
    {
        decision.reason = "The first process cannot be ended.";
    }
    else if (row->user_id != own_user)
    {
        decision.reason = "Owned by " + row->user + ".";
    }
    else if (row->file_portal)
    {
        decision.reason = "Apps need this service to open and save files.";
    }
    else
    {
        decision.allowed = true;
    }
    return decision;
}

std::string QuestionTitle(const std::string& name)
{
    return "End \"" + name + "\"?";
}

std::string QuestionBody()
{
    return "The program is asked to stop and is forced to after 2 seconds. What it has not saved "
           "is lost.";
}

std::string SignalFailure(const std::string& name, int error)
{
    switch (error)
    {
    case EPERM:
        return "\"" + name + "\" belongs to someone else and was not ended.";
    case ESRCH:
        return "\"" + name + "\" had already ended.";
    default:
        return "\"" + name +
               "\" could not be ended: " + UI::DescribeError(UI::KindOfErrno(error)).sentence;
    }
}

std::string Ending(const std::string& name)
{
    return "Ending \"" + name + "\"...";
}

} // namespace FeatherOS::TasksApp
