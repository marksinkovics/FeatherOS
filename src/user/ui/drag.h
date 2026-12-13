#ifndef FEATHEROS_USER_UI_DRAG_H
#define FEATHEROS_USER_UI_DRAG_H

#include "user/desktop/wire/messages.h"
#include "user/ui/file_list.h"

#include <stdint.h>

#include <string>
#include <vector>

// Drag and drop as widgets see it (docs/design/drag-and-drop.md section 3).
namespace FeatherOS::UI
{

// What a widget offers when a drag starts on it: UTF-8 text, or an encoded file list.
struct DragData
{
    Desktop::Wire::ClipboardKind kind = Desktop::Wire::ClipboardKind::Text;
    uint32_t actions = Desktop::Wire::DragCopy; // DragCopy, DragMove
    std::string bytes;
};

// All a target learns before the drop.
struct DragInfo
{
    uint32_t drag = 0; // the compositor's number
    Desktop::Wire::ClipboardKind kind = Desktop::Wire::ClipboardKind::Text;
    uint32_t actions = 0;
    uint32_t count = 0;
    uint8_t modifiers = 0;
};

struct DropData
{
    Desktop::Wire::ClipboardKind kind = Desktop::Wire::ClipboardKind::Text;
    std::string text;                 // Text
    std::vector<FileListEntry> files; // Files
    // The source is not a trusted program.
    bool restricted = false;
};

// Whether the path still names the file the source meant, links not followed. A receiver acts on
// no entry for which this is false (R6).
bool FileStillThere(const FileListEntry& entry);

} // namespace FeatherOS::UI

#endif
