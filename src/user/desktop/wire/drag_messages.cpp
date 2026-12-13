#include "user/desktop/wire/messages.h"

namespace FeatherOS::Desktop::Wire
{

bool ValidDragStart(const DragStart& start)
{
    return start.id != 0 &&
           (start.kind == static_cast<uint32_t>(ClipboardKind::Text) ||
            start.kind == static_cast<uint32_t>(ClipboardKind::Files)) &&
           start.actions != 0 && (start.actions & ~DragActions) == 0;
}

bool ValidDragAccept(const DragAccept& accept)
{
    return accept.action == 0 || accept.action == DragCopy || accept.action == DragMove;
}

bool ValidDragChunk(const ClipboardSet& chunk)
{
    if ((chunk.flags & ClipboardDrag) == 0)
    {
        return false;
    }
    ClipboardSet plain = chunk;
    plain.flags &= ~ClipboardDrag;
    return ValidClipboardChunk(plain);
}

} // namespace FeatherOS::Desktop::Wire
