#ifndef FEATHEROS_USER_APPS_TASKS_APP_H
#define FEATHEROS_USER_APPS_TASKS_APP_H

#include "user/apps/tasks/view.h"
#include "user/ui/application.h"

#include <memory>

namespace FeatherOS::TasksApp
{

// The Task Manager's window and menus, for a connected program; null when no window opens. The
// view, `source` and `names` must live as long as the application steps.
std::unique_ptr<View> Open(UI::Application& application, Source& source, UserNames names,
                           System* system = nullptr);

// Reads /proc.
Source& SystemSource();

} // namespace FeatherOS::TasksApp

#endif
