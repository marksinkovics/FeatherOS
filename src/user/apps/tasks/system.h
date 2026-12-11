#ifndef FEATHEROS_USER_APPS_TASKS_SYSTEM_H
#define FEATHEROS_USER_APPS_TASKS_SYSTEM_H

#include "user/apps/tasks/services.h"

#include <stdint.h>

#include <vector>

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
    virtual bool ReadServices(std::vector<ServiceInfo>* services) = 0;

protected:
    System() = default;
    System(const System&) = default;
    System& operator=(const System&) = default;
};

// The real one: `kill`, /proc and the files of `init`.
System& SystemHost();

} // namespace FeatherOS::TasksApp

#endif
