#ifndef FEATHEROS_USER_APPS_SETTINGS_ADMIN_DIALOG_H
#define FEATHEROS_USER_APPS_SETTINGS_ADMIN_DIALOG_H

#include "admin.h"

#include "user/ui/window.h"

#include <stdint.h>

#include <functional>
#include <memory>
#include <string_view>

namespace FeatherOS::SettingsApp
{

// The administrator's dialog (design M44 1.6, I17): the command in words, one protected field for
// the person's own password, Cancel and OK. The password goes from the field into the feed in one
// step and the field is wiped; it is asked each time, never kept. The command then runs through the
// runner while the window stays usable. A failure is shown as "Not changed" with the program's
// line and a Try Again that asks again.
//
// `window` and `runner` outlive the object. Destroying it ends what it started and drops the
// password.
class AdminDialog
{
public:
    using Done = std::function<void(const AdminResult&)>;

    static constexpr uint32_t PollMs = 50;

    AdminDialog(UI::Window& window, AdminRunner& runner);
    AdminDialog(const AdminDialog&) = delete;
    AdminDialog& operator=(const AdminDialog&) = delete;
    ~AdminDialog();

    // False, and no dialog, for a value the row refuses, another dialog open, or a request in
    // progress. `done` runs once with the outcome; a Cancel or Escape does not call it.
    bool Ask(AdminAction action, std::string_view value, Done done);
    bool Busy() const;

    // What the dialog's callbacks share; opaque.
    struct State;

private:
    std::shared_ptr<State> m_state;
};

} // namespace FeatherOS::SettingsApp

#endif
