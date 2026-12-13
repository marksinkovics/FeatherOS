#ifndef FEATHEROS_USER_APPS_TASKS_SERVICES_H
#define FEATHEROS_USER_APPS_TASKS_SERVICES_H

#include "user/init_control.h"

#include <string>

namespace FeatherOS::TasksApp
{

// One row of the Services tab, from one entry of `init`'s list.
struct ServiceInfo
{
    std::string name;
    User::Init::State state = User::Init::State::Stopped;
    bool at_boot = false;
    // `init` refuses to stop or restart it.
    bool core = false;

    bool operator==(const ServiceInfo& other) const = default;
};

ServiceInfo ServiceInfoOf(const User::Init::Entry& entry);

// Running, Stopped, Ran at start, Failed or Off.
const char* StateWord(const ServiceInfo& service);
// Yes, No, or "Needed by the system" for a core service.
const char* AtBootWord(const ServiceInfo& service);

struct Buttons
{
    bool start = false;
    bool stop = false;
    bool restart = false;
    // Why nothing is enabled; empty when something is.
    std::string reason;
};

// `service` is the selected row, or null.
Buttons ButtonsFor(const ServiceInfo* service);

} // namespace FeatherOS::TasksApp

#endif
