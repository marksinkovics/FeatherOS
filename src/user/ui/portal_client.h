#ifndef FEATHEROS_USER_UI_PORTAL_CLIENT_H
#define FEATHEROS_USER_UI_PORTAL_CLIENT_H

#include "file_dialog.h"
#include "portal_wire.h"

#include <functional>
#include <memory>
#include <string>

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

// The file of a drop on this confined app, by the compositor's drag number; -1 when the portal has
// none for this process (G2); `name` gets the file's last component. Waits for the answer, at most
// DropAnswerMs.
constexpr int DropAnswerMs = 2500;
int TakeDroppedFile(uint32_t drag, std::string* name = nullptr);

// Full Disk Access for this confined app, `app_id` being its own (folder-grants.md D8): the
// portal asks the user. False when it was not sent: no portal, or another request of this process
// waits. The answer is read with FullAccessAnswered, which does not wait.
bool AskFullAccess(const std::string& app_id);
// True once the answer came, with it in `error`: None allowed, Cancelled denied, NotPermitted
// refused, Failed when the link was lost.
bool FullAccessAnswered(PortalError* error);

} // namespace FeatherOS::UI

#endif
