#include "user/desktop/client/access_provider.h"

#include "user/desktop/client/connection.h"

#include <algorithm>
#include <cstring>

namespace FeatherOS::Desktop
{

namespace
{

constexpr size_t MaxAccessString = Wire::AccessTextLength - 1;

int32_t Clamp(int32_t value)
{
    return std::clamp(value, -AccessProvider::MaxCoordinate, AccessProvider::MaxCoordinate);
}

void ClampRectangle(int32_t* x, int32_t* y, int32_t* width, int32_t* height)
{
    *x = Clamp(*x);
    *y = Clamp(*y);
    *width = std::clamp(*width, 0, AccessProvider::MaxCoordinate);
    *height = std::clamp(*height, 0, AccessProvider::MaxCoordinate);
}

uint32_t ValidStatus(uint32_t status)
{
    return Wire::ValidAccessStatus(status) ? status : Wire::AccessRefused;
}

void CopyText(char* field, std::string_view text)
{
    const std::string clean = AccessProvider::CleanText(text, MaxAccessString);
    std::memset(field, 0, Wire::AccessTextLength);
    std::copy(clean.begin(), clean.end(), field);
}

} // namespace

AccessProvider::~AccessProvider() = default;

uint32_t AccessProvider::OnNodeAt(uint32_t, int32_t, int32_t, AccessRef*)
{
    return Wire::AccessRefused;
}

uint32_t AccessProvider::OnRange(uint32_t, AccessRef, uint32_t, uint32_t, uint32_t,
                                 Wire::AccessRange*)
{
    return Wire::AccessRefused;
}

void AccessProvider::OnFlags(uint32_t) {}

void AccessProvider::SetFlags(uint32_t flags)
{
    m_flags = flags;
    OnFlags(flags);
}

uint32_t AccessProvider::Flags() const
{
    return m_flags;
}

bool AccessProvider::SendsEvents() const
{
    return (m_flags & Wire::AccessSendFocusEvents) != 0;
}

std::string AccessProvider::CleanText(std::string_view text, size_t limit, bool keep_layout)
{
    std::string out;
    out.reserve(std::min(text.size(), limit));
    size_t at = 0;
    while (at < text.size())
    {
        const size_t used = Wire::Utf8SequenceLength(text.data() + at, text.size() - at);
        const size_t take = used == 0 ? 1 : used;
        if (out.size() + take > limit)
        {
            break;
        }
        const auto lead = static_cast<uint8_t>(text[at]);
        if (used == 0)
        {
            out += '?';
        }
        else if ((lead < 0x20 && (keep_layout ? lead != '\t' && lead != '\n' : true)) ||
                 lead == 0x7F)
        {
            out += ' ';
        }
        else if (used == 2 && lead == 0xC2 && static_cast<uint8_t>(text[at + 1]) < 0xA0)
        {
            out.append(2, ' ');
        }
        else
        {
            out.append(text.data() + at, used);
        }
        at += take;
    }
    return out;
}

bool AccessProvider::Admit(int64_t now_ms)
{
    if (now_ms - m_budget_start >= static_cast<int64_t>(BudgetWindowMs) || now_ms < m_budget_start)
    {
        m_budget_start = now_ms;
        m_budget_used = 0;
    }
    return m_budget_used++ < BudgetQueries;
}

bool AccessProvider::Refuse(Connection& connection, uint32_t surface,
                            const Wire::AccessQuery& query, uint32_t status)
{
    status = ValidStatus(status);
    switch (query.kind)
    {
    case Wire::QueryChildren:
    {
        Wire::AccessChildren body = {};
        body.serial = query.serial;
        body.status = status;
        return connection.SendAccess(surface, body);
    }
    case Wire::QueryString:
    {
        Wire::AccessString body = {};
        body.serial = query.serial;
        body.status = status;
        return connection.SendAccess(surface, body);
    }
    case Wire::QueryRectangles:
    case Wire::QueryUnitRange:
    {
        Wire::AccessRange body = {};
        body.serial = query.serial;
        body.status = status;
        return connection.SendAccess(surface, body);
    }
    default:
    {
        Wire::AccessNode body = {};
        body.serial = query.serial;
        body.status = status;
        return connection.SendAccess(surface, body);
    }
    }
}

bool AccessProvider::Answer(Connection& connection, uint32_t surface,
                            const Wire::AccessQuery& query, int64_t now_ms)
{
    if (!Wire::ValidAccessQuery(query))
    {
        return Refuse(connection, surface, query, Wire::AccessRefused);
    }
    if (!Admit(now_ms))
    {
        return Refuse(connection, surface, query, Wire::AccessBusy);
    }
    switch (query.kind)
    {
    case Wire::QueryNode:
        return AnswerNode(connection, surface, query.serial, {query.widget, query.sub});
    case Wire::QueryNodeAtPoint:
    {
        AccessRef ref;
        const uint32_t status =
            OnNodeAt(surface, static_cast<int32_t>(query.a), static_cast<int32_t>(query.b), &ref);
        if (status != Wire::AccessOk)
        {
            return Refuse(connection, surface, query, status);
        }
        return AnswerNode(connection, surface, query.serial, ref);
    }
    case Wire::QueryChildren:
        return AnswerChildren(connection, surface, query);
    case Wire::QueryString:
        return AnswerString(connection, surface, query);
    case Wire::QueryRectangles:
    case Wire::QueryUnitRange:
        return AnswerRange(connection, surface, query);
    default:
        return Refuse(connection, surface, query, Wire::AccessRefused);
    }
}

bool AccessProvider::AnswerNode(Connection& connection, uint32_t surface, uint32_t serial,
                                AccessRef ref)
{
    AccessNodeData data;
    const uint32_t status = OnNode(surface, ref, &data);
    Wire::AccessNode node = {};
    node.serial = serial;
    if (status != Wire::AccessOk)
    {
        node.status = ValidStatus(status);
        return connection.SendAccess(surface, node);
    }
    node.status = Wire::AccessOk;
    node.widget = ref.widget;
    node.sub = ref.sub;
    node.parent_widget = data.parent.widget;
    node.parent_sub = data.parent.sub;
    node.role = data.role <= Wire::MaxAccessRole ? data.role : 0;
    node.states = data.states & Wire::AccessStateBits;
    node.actions = data.actions & Wire::AccessActionBits;
    node.x = data.x;
    node.y = data.y;
    node.width = data.width;
    node.height = data.height;
    ClampRectangle(&node.x, &node.y, &node.width, &node.height);
    node.child_count = data.child_count;
    node.set_size = data.set_size;
    node.set_index = data.set_size == 0 ? 0 : std::min<uint32_t>(data.set_index, data.set_size - 1);
    node.value = data.value;
    node.minimum = data.minimum;
    node.maximum = std::max(data.minimum, data.maximum);
    node.step = data.step;
    node.text_length = std::min(data.text_length, Wire::MaxAccessTextBytes);
    if ((node.states & AccessStateProtected) != 0 && !data.protected_in_clusters)
    {
        node.text_length = 0;
        data.caret = Wire::AccessNone;
        data.anchor = Wire::AccessNone;
    }
    node.caret = data.caret <= node.text_length ? data.caret : Wire::AccessNone;
    node.anchor = data.anchor <= node.text_length ? data.anchor : Wire::AccessNone;
    node.relation = data.relation <= Wire::MaxAccessRelation ? data.relation : 0;
    if (node.relation != 0)
    {
        node.relation_widget = data.relation_node.widget;
        node.relation_sub = data.relation_node.sub;
    }
    CopyText(node.identifier, data.identifier);
    return connection.SendAccess(surface, node);
}

bool AccessProvider::AnswerChildren(Connection& connection, uint32_t surface,
                                    const Wire::AccessQuery& query)
{
    Wire::AccessChildren body = {};
    body.serial = query.serial;
    AccessRef out[Wire::MaxAccessChildren] = {};
    uint32_t count = 0;
    uint32_t total = 0;
    const uint32_t status = OnChildren(surface, {query.widget, query.sub}, query.a, out,
                                       Wire::MaxAccessChildren, &count, &total);
    if (status != Wire::AccessOk)
    {
        body.status = ValidStatus(status);
        return connection.SendAccess(surface, body);
    }
    count = std::min(count, Wire::MaxAccessChildren);
    body.status = Wire::AccessOk;
    body.first = std::min(query.a, total);
    body.count = count;
    // The reply must be consistent with itself: a model that lists past its own total is cut.
    body.total = total;
    if (uint64_t{body.first} + count > total)
    {
        body.count = 0;
    }
    for (uint32_t index = 0; index < body.count; ++index)
    {
        body.children[index] = {out[index].widget, out[index].sub};
    }
    return connection.SendAccess(surface, body);
}

bool AccessProvider::AnswerString(Connection& connection, uint32_t surface,
                                  const Wire::AccessQuery& query)
{
    AccessNodeData data;
    const uint32_t status = OnNode(surface, {query.widget, query.sub}, &data);
    Wire::AccessString body = {};
    body.serial = query.serial;
    if (status != Wire::AccessOk)
    {
        body.status = ValidStatus(status);
        return connection.SendAccess(surface, body);
    }
    std::string kept;
    std::string_view view;
    switch (query.a)
    {
    case Wire::StringName:
        kept = CleanText(data.name, MaxAccessString);
        view = kept;
        break;
    case Wire::StringDescription:
        kept = CleanText(data.description, MaxAccessString);
        view = kept;
        break;
    case Wire::StringShortcut:
        kept = CleanText(data.shortcut, MaxAccessString);
        view = kept;
        break;
    default:
        // A protected field's text never leaves the program, whatever the model says.
        if ((data.states & AccessStateProtected) == 0)
        {
            view = data.text.substr(0, Wire::MaxAccessTextBytes);
        }
        break;
    }
    if (query.b > view.size())
    {
        body.status = Wire::AccessRefused;
        return connection.SendAccess(surface, body);
    }
    // A reader may name a byte inside a character; the piece starts at the next one.
    size_t start = query.b;
    while (start < view.size() && (static_cast<uint8_t>(view[start]) & 0xC0) == 0x80)
    {
        ++start;
    }
    const std::string piece =
        CleanText(view.substr(start), MaxAccessString, query.a == Wire::StringValue);
    body.status = Wire::AccessOk;
    body.kind = query.a;
    body.offset = static_cast<uint32_t>(start);
    body.total = static_cast<uint32_t>(view.size());
    std::copy(piece.begin(), piece.end(), body.text);
    return connection.SendAccess(surface, body);
}

bool AccessProvider::AnswerRange(Connection& connection, uint32_t surface,
                                 const Wire::AccessQuery& query)
{
    Wire::AccessRange range = {};
    const uint32_t status =
        OnRange(surface, {query.widget, query.sub}, query.kind, query.a, query.b, &range);
    Wire::AccessRange body = {};
    body.serial = query.serial;
    if (status != Wire::AccessOk)
    {
        body.status = ValidStatus(status);
        return connection.SendAccess(surface, body);
    }
    body.status = Wire::AccessOk;
    body.begin = range.begin;
    body.end = std::max(range.begin, range.end);
    body.count = std::min(range.count, Wire::MaxAccessRectangles);
    for (uint32_t index = 0; index < body.count; ++index)
    {
        Wire::AccessRectangle rectangle = range.rectangles[index];
        ClampRectangle(&rectangle.x, &rectangle.y, &rectangle.width, &rectangle.height);
        body.rectangles[index] = rectangle;
    }
    return connection.SendAccess(surface, body);
}

bool AccessProvider::Perform(Connection& connection, uint32_t surface,
                             const Wire::AccessAction& action, int64_t now_ms)
{
    Wire::AccessDone done = {action.serial, Wire::AccessRefused};
    if (!Wire::ValidAccessAction(action))
    {
        return connection.SendAccess(surface, done);
    }
    if (!Admit(now_ms))
    {
        done.status = Wire::AccessBusy;
        return connection.SendAccess(surface, done);
    }
    const uint32_t bit = action.action;
    if (bit != 0 && (bit & (bit - 1)) == 0 && (bit & ~Wire::AccessActionBits) == 0)
    {
        const std::string text = CleanText(action.text, MaxAccessString, true);
        done.status = ValidStatus(OnAction(surface, {action.widget, action.sub}, bit,
                                           static_cast<int32_t>(action.value), text));
    }
    return connection.SendAccess(surface, done);
}

bool AccessProvider::Event(Connection& connection, uint32_t surface, Wire::AccessEvent event,
                           int64_t now_ms)
{
    if (!SendsEvents() || event.kind > AccessEventReset)
    {
        return false;
    }
    if (now_ms - m_event_start >= static_cast<int64_t>(EventWindowMs) || now_ms < m_event_start)
    {
        m_event_start = now_ms;
        m_events = 0;
        m_reset_sent = false;
    }
    if (m_events >= EventsPerWindow)
    {
        if (m_reset_sent)
        {
            return false;
        }
        m_reset_sent = true;
        event = {};
        event.kind = AccessEventReset;
    }
    else
    {
        ++m_events;
    }
    ClampRectangle(&event.x, &event.y, &event.width, &event.height);
    event.window = surface;
    return connection.SendAccess(surface, event);
}

bool AccessProvider::Announce(Connection& connection, uint32_t surface, std::string_view text,
                              bool urgent, int64_t now_ms)
{
    if (!SendsEvents())
    {
        return false;
    }
    if (now_ms - m_announce_start >= 1000 || now_ms < m_announce_start)
    {
        m_announce_start = now_ms;
        m_announced = 0;
    }
    if (m_announced >= AnnouncementsPerSecond)
    {
        return false;
    }
    ++m_announced;
    Wire::AccessAnnounce body = {};
    body.urgency = urgent ? Wire::AnnounceUrgent : 0;
    CopyText(body.text, text);
    return connection.SendAccess(surface, body);
}

} // namespace FeatherOS::Desktop
