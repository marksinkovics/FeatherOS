#ifndef FEATHEROS_USER_UITEST_RUN_H
#define FEATHEROS_USER_UITEST_RUN_H

#include "user/uitest/commands.h"
#include "user/uitest/guest_backend.h"

#include <string>

namespace FeatherOS::UITestCore
{

struct Outcome
{
    // 0 done; 1 nothing found or time ran out; 2 refused, or the compositor or program failed.
    int code = 0;
    std::string out;
    std::string err;
};

// Runs a parsed command on a backend that has started. `wait` limits are in the backend's time.
Outcome Run(GuestBackend& backend, const Command& command);

} // namespace FeatherOS::UITestCore

#endif
