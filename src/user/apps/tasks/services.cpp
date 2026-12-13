#include "user/apps/tasks/services.h"

#include <string.h>

namespace FeatherOS::TasksApp
{

namespace Init = FeatherOS::User::Init;

ServiceInfo ServiceInfoOf(const Init::Entry& entry)
{
    ServiceInfo info;
    info.name = std::string(entry.name, strnlen(entry.name, Init::NameSize));
    info.state = entry.state;
    info.at_boot = (entry.flags & Init::FlagEnabledAtBoot) != 0;
    info.core = (entry.flags & Init::FlagCore) != 0;
    return info;
}

const char* StateWord(const ServiceInfo& service)
{
    switch (service.state)
    {
    case Init::State::Running:
        return "Running";
    case Init::State::Stopped:
        return "Stopped";
    case Init::State::Finished:
        return "Ran at start";
    case Init::State::Failed:
        return "Failed";
    case Init::State::Disabled:
        return "Off";
    }
    return "Stopped";
}

const char* AtBootWord(const ServiceInfo& service)
{
    if (service.core)
    {
        return "Needed by the system";
    }
    return service.at_boot ? "Yes" : "No";
}

Buttons ButtonsFor(const ServiceInfo* service)
{
    Buttons buttons;
    if (service == nullptr)
    {
        buttons.reason = "Select a service.";
    }
    else if (service->core)
    {
        buttons.reason = "Needed by the system.";
    }
    else if (service->state == Init::State::Running)
    {
        buttons.stop = true;
        buttons.restart = true;
    }
    else
    {
        buttons.start = true;
    }
    return buttons;
}

} // namespace FeatherOS::TasksApp
