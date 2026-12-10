#include "user/desktop/wire/messages.h"

namespace FeatherOS::Desktop::Wire
{

namespace
{

size_t StringLength(const char* field, size_t length)
{
    size_t at = 0;
    while (at < length && field[at] != 0)
    {
        ++at;
    }
    return at;
}

// Everything of the struct after the serial and the status is zero.
template <typename Body> bool EmptyAfterStatus(const Body& body)
{
    const auto* bytes = reinterpret_cast<const uint8_t*>(&body);
    for (size_t at = 2 * sizeof(uint32_t); at < sizeof(Body); ++at)
    {
        if (bytes[at] != 0)
        {
            return false;
        }
    }
    return true;
}

// A rectangle with no negative side that does not end past int32.
bool ValidExtent(int32_t x, int32_t y, int32_t width, int32_t height)
{
    return width >= 0 && height >= 0 && int64_t{x} + width <= INT32_MAX &&
           int64_t{y} + height <= INT32_MAX;
}

bool AccessText(const char* field)
{
    return ValidDisplayString(field, AccessTextLength, true, true);
}

} // namespace

bool ValidAccessStatus(uint32_t status)
{
    return status <= AccessBusy;
}

bool ValidAccessAttach(const AccessAttach& attach)
{
    // The reader's keys (AccessAttachKeys) are refused until the key path is built (Y5).
    return (attach.flags & ~(AccessAttachTree | AccessAttachHighlight)) == 0;
}

bool ValidAccessState(const AccessState& state)
{
    return (state.flags & ~(AccessQueriesMayCome | AccessSendFocusEvents)) == 0;
}

bool ValidAccessQuery(const AccessQuery& query)
{
    switch (query.kind)
    {
    case QueryNode:
        return query.a == 0 && query.b == 0 && query.c == 0;
    case QueryChildren:
        return query.b == 0 && query.c == 0;
    case QueryString:
        return query.a >= StringName && query.a <= StringShortcut &&
               query.b <= MaxAccessTextBytes && query.c == 0;
    case QueryRectangles:
        return query.a <= query.b && query.b <= MaxAccessTextBytes && query.c == 0;
    case QueryNodeAtPoint:
        return query.a <= MaxAccessPoint && query.b <= MaxAccessPoint && query.c == 0;
    case QueryUnitRange:
        return query.a < AccessUnitCount && query.b <= MaxAccessTextBytes && query.c == 0;
    default:
        return false;
    }
}

bool ValidAccessNode(const AccessNode& node)
{
    if (!ValidAccessStatus(node.status))
    {
        return false;
    }
    if (node.status != AccessOk)
    {
        return EmptyAfterStatus(node);
    }
    const bool set = node.set_size == 0 ? node.set_index == 0 : node.set_index < node.set_size;
    return node.role <= MaxAccessRole && (node.states & ~AccessStateBits) == 0 &&
           (node.actions & ~AccessActionBits) == 0 && node.relation <= MaxAccessRelation &&
           node.minimum <= node.maximum && node.width >= 0 && node.height >= 0 &&
           node.text_length <= MaxAccessTextBytes && set &&
           (node.caret == AccessNone || node.caret <= node.text_length) &&
           (node.anchor == AccessNone || node.anchor <= node.text_length) &&
           AccessText(node.identifier);
}

bool ValidAccessChildren(const AccessChildren& children)
{
    if (!ValidAccessStatus(children.status) || children.count > MaxAccessChildren)
    {
        return false;
    }
    for (uint32_t index = children.count; index < MaxAccessChildren; ++index)
    {
        if (children.children[index].widget != 0 || children.children[index].sub != 0)
        {
            return false;
        }
    }
    if (children.status != AccessOk)
    {
        return EmptyAfterStatus(children);
    }
    return static_cast<uint64_t>(children.first) + children.count <= children.total;
}

bool ValidAccessString(const AccessString& string)
{
    if (!ValidAccessStatus(string.status))
    {
        return false;
    }
    if (string.status != AccessOk)
    {
        return EmptyAfterStatus(string);
    }
    const size_t length = StringLength(string.text, AccessTextLength);
    return string.kind >= StringName && string.kind <= StringShortcut &&
           string.total <= MaxAccessTextBytes && string.offset <= string.total &&
           length <= string.total - string.offset && AccessText(string.text);
}

bool ValidAccessRange(const AccessRange& range)
{
    if (!ValidAccessStatus(range.status) || range.count > MaxAccessRectangles)
    {
        return false;
    }
    for (uint32_t index = 0; index < MaxAccessRectangles; ++index)
    {
        const AccessRectangle& rectangle = range.rectangles[index];
        const bool used = index < range.count && range.status == AccessOk;
        if (used ? (rectangle.width < 0 || rectangle.height < 0)
                 : (rectangle.x != 0 || rectangle.y != 0 || rectangle.width != 0 ||
                    rectangle.height != 0))
        {
            return false;
        }
    }
    if (range.status != AccessOk)
    {
        return EmptyAfterStatus(range);
    }
    return range.begin <= range.end;
}

bool ValidAccessDone(const AccessDone& done)
{
    return ValidAccessStatus(done.status);
}

bool ValidAccessAction(const AccessAction& action)
{
    return AccessText(action.text);
}

bool ValidAccessHighlight(const AccessHighlight& highlight)
{
    if (highlight.width == 0 || highlight.height == 0)
    {
        return highlight.width == 0 && highlight.height == 0;
    }
    return ValidExtent(highlight.x, highlight.y, highlight.width, highlight.height);
}

bool ValidAccessEvent(const AccessEvent& event)
{
    return ValidExtent(event.x, event.y, event.width, event.height);
}

bool ValidAccessAnnounce(const AccessAnnounce& announce)
{
    return announce.urgency <= AnnounceUrgent && AccessText(announce.text);
}

} // namespace FeatherOS::Desktop::Wire
