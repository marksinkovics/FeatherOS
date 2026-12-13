#ifndef FEATHEROS_USER_DESKTOP_SHELL_DROPS_H
#define FEATHEROS_USER_DESKTOP_SHELL_DROPS_H

#include "user/apps/files/file_info.h"
#include "user/desktop/session/session_client.h"
#include "user/desktop/trash/trash.h"
#include "user/ui/drag.h"

#include <stddef.h>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

// What the dock and the desk do with a drag (docs/design/drag-and-drop.md, D7).
namespace FeatherOS::Desktop::Shell
{

enum class DocumentDrop : uint8_t
{
    Ready,
    // An entry no longer names the file the source meant (R6).
    Changed,
    Unreadable,
    // The app does not take a file of this type.
    NotTaken,
};

// Opens every entry as a document for the app `app`. Anything but Ready leaves nothing open and
// *failed is the entry's last name. A Ready request is closed with CloseDocuments. With
// `confined_home`, the app is confined and nothing in that home's Library is opened for it.
DocumentDrop OpenDocuments(const std::vector<UI::FileListEntry>& entries, std::string_view app,
                           Session::LaunchWith* with, std::string* failed,
                           std::string_view confined_home = {});
void CloseDocuments(Session::LaunchWith& with);

struct FileDrop
{
    size_t moved = 0;
    // The last name and the sentence of the first entry that stayed; both empty when none did.
    std::string failed;
    std::string reason;
};

FileDrop TrashDropped(Trash::Files& files, std::string_view home,
                      const std::vector<UI::FileListEntry>& entries, std::string_view date);

// Moves the entries into the home folder, within its volume only; a taken name keeps both.
FileDrop MoveDropped(FilesApp::OperationFiles& files, std::string_view home,
                     const std::vector<UI::FileListEntry>& entries);

std::string HomeDropFailedText(std::string_view name, std::string_view reason);

// A folder offered as a file drag. Copy only, so that no target may move it away.
std::optional<UI::DragData> FolderDrag(const std::string& path);

} // namespace FeatherOS::Desktop::Shell

#endif
