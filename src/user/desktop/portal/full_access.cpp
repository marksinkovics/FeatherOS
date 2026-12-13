#include "user/desktop/portal/full_access.h"

#include "user/desktop/portal/server.h"
#include "user/desktop/session/grant_store.h"

#include <string.h>

#include <utility>

namespace FeatherOS::Desktop::Portal
{

std::string RequestedAppId(const UI::PortalAskFullAccess& request)
{
    const size_t length = strnlen(request.app_id, sizeof(request.app_id));
    if (length == sizeof(request.app_id))
    {
        return "";
    }
    std::string app_id(request.app_id, length);
    return Session::ValidGrantAppId(app_id) ? app_id : "";
}

void AskFullAccess(FullAccessDesk& desk, PortalUi& ui, const std::string& app_id, uint64_t process,
                   std::function<void(UI::PortalError)> answer)
{
    if (app_id.empty() || process == 0 || ui.Busy() || !desk.Asked(app_id, process))
    {
        answer(UI::PortalError::NotPermitted);
        return;
    }
    ui.AskFullAccess(app_id,
                     [&desk, app_id, process, answer = std::move(answer)](bool allowed)
                     {
                         if (!allowed)
                         {
                             answer(UI::PortalError::Cancelled);
                             return;
                         }
                         answer(desk.Grant(app_id, process) ? UI::PortalError::None
                                                            : UI::PortalError::Failed);
                     });
}

} // namespace FeatherOS::Desktop::Portal
