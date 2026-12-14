#ifndef FEATHEROS_USER_DESKTOP_PORTAL_FULL_ACCESS_H
#define FEATHEROS_USER_DESKTOP_PORTAL_FULL_ACCESS_H

#include "user/ui/portal_wire.h"

#include <stdint.h>

#include <functional>
#include <string>

namespace FeatherOS::Desktop::Portal
{

class PortalUi;

// `desktop`'s side of a Full Disk Access request (docs/design/folder-grants.md 6).
class FullAccessDesk
{
public:
    virtual ~FullAccessDesk() = default;

    // FullAccessAsked: `process` is a running confined app of `app_id` without Full Disk Access.
    virtual bool Asked(const std::string& app_id, uint64_t process) = 0;
    // SetFullAccess, read-only: the portal never asks for "allow changes".
    virtual bool Grant(const std::string& app_id, uint64_t process) = 0;
};

// Empty when the record holds no valid app id.
std::string RequestedAppId(const UI::PortalAskFullAccess& request);

// Calls `answer` once: at once when another dialog is up or `desktop` refuses, else when the
// user closed the dialog. Only an Allow grants anything.
void AskFullAccess(FullAccessDesk& desk, PortalUi& ui, const std::string& app_id, uint64_t process,
                   std::function<void(UI::PortalError)> answer);

} // namespace FeatherOS::Desktop::Portal

#endif
