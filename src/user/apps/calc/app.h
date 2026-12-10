#ifndef FEATHEROS_USER_APPS_CALC_APP_H
#define FEATHEROS_USER_APPS_CALC_APP_H

#include "view.h"

#include "user/ui/application.h"

#include <memory>

namespace FeatherOS::CalcApp
{

// The Calculator's window, size and menus, for a connected program; null when no window opens.
// The view must live as long as the application steps.
std::unique_ptr<View> Open(UI::Application& application);

} // namespace FeatherOS::CalcApp

#endif
