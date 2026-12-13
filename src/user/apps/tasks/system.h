#ifndef FEATHEROS_USER_APPS_TASKS_SYSTEM_H
#define FEATHEROS_USER_APPS_TASKS_SYSTEM_H

#include "user/init_query.h"
#include "user/ui/admin_runner.h"

#include <stdint.h>

namespace FeatherOS::TasksApp
{

// What End Task and the Services tab ask of the machine; a test stands in for it.
class System
{
public:
    virtual ~System() = default;
    // The user whose processes End Task may end.
    virtual uint64_t UserId() = 0;
    // `kill`; 0, or the errno.
    virtual int Signal(uint64_t pid, int signal) = 0;
    // Whether the process `pid` that started at `start_ms` is still there: a reused ID is not.
    virtual bool Running(uint64_t pid, uint64_t start_ms) = 0;
    // What asks `init` for its list; null lists nothing.
    virtual User::Init::Lister* Services() = 0;
    // What runs the administrator's commands; null disables the Services buttons.
    virtual UI::AdminRunner* Runner() = 0;

protected:
    System() = default;
    System(const System&) = default;
    System& operator=(const System&) = default;
};

// The real one: `kill`, /proc, `init`'s control socket and `sudo`.
System& SystemHost();

} // namespace FeatherOS::TasksApp

#endif
