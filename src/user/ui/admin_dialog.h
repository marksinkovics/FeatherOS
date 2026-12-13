#ifndef FEATHEROS_USER_UI_ADMIN_DIALOG_H
#define FEATHEROS_USER_UI_ADMIN_DIALOG_H

#include "user/admin_actions.h"
#include "user/ui/admin_runner.h"
#include "user/ui/window.h"

#include <stdint.h>

#include <functional>
#include <memory>
#include <string_view>

namespace FeatherOS::UI
{

// The administrator's dialog (design M44 1.6, I17): the command in words, one protected field for
// the person's own password, Cancel and OK. The password goes from the field into the feed in one
// step and the field is wiped; it is asked each time, never kept. The command then runs through the
// runner while the window stays usable. A failure is shown as "Not changed" with the program's
// line and a Try Again that asks again.
//
// ChangePassword has its own form instead: the current password and the new one twice, all
// protected. Nothing goes into the feed until the two new ones are equal and not empty.
//
// `window` and `runner` outlive the object. Destroying it ends what it started and drops the
// password.
class AdminDialog
{
public:
    using Done = std::function<void(const AdminResult&)>;

    static constexpr uint32_t PollMs = 50;

    AdminDialog(Window& window, AdminRunner& runner);
    AdminDialog(const AdminDialog&) = delete;
    AdminDialog& operator=(const AdminDialog&) = delete;
    ~AdminDialog();

    // False, and no dialog, for a value the row refuses, another dialog open, or a request in
    // progress. `done` runs once with the outcome; a Cancel or Escape does not call it.
    bool Ask(User::Admin::Action action, std::string_view value, Done done);
    bool Busy() const;

    // What the dialog's callbacks share; opaque.
    struct State;

private:
    std::shared_ptr<State> m_state;
};

} // namespace FeatherOS::UI

#endif
