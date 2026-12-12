#ifndef FEATHEROS_USER_APPS_VIEWER_APP_H
#define FEATHEROS_USER_APPS_VIEWER_APP_H

#include "view.h"

#include "user/ui/application.h"

#include <memory>
#include <string>

namespace FeatherOS::ViewerApp
{

// The Viewer's window, title and menus for a connected program, showing `loaded` as the picture
// at `path`; null when no window opens. The caller decodes first, so that the file's bytes are
// gone before the window's buffers exist. The view must live as long as the application steps.
std::unique_ptr<View> Open(UI::Application& application, Source& source, const std::string& path,
                           Loaded loaded);

} // namespace FeatherOS::ViewerApp

#endif
