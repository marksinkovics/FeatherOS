#ifndef FEATHEROS_USER_UI_PORTAL_CLIENT_H
#define FEATHEROS_USER_UI_PORTAL_CLIENT_H

#include "file_dialog.h"

#include <functional>
#include <memory>

namespace FeatherOS::UI
{

class Window;

// A confined app (one with a view) never opens a path the user chose: the portal shows the
// dialog and hands over a descriptor or a grant (docs/design/security-S8.md). Asked once per
// process, from the kernel; never from the environment.
bool UsesPortal();

// `done` gets null when the user cancelled, the portal is not there or refused, or another request
// of this process is still waiting; the portal says what went wrong in its own dialog.
void ShowPortalFileDialog(Window& window, const FileDialogOptions& options, bool save,
                          std::function<void(std::unique_ptr<Document>)> done);

} // namespace FeatherOS::UI

#endif
