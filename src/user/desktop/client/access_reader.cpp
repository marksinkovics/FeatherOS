#include "user/desktop/client/access_reader.h"

#include <string.h>

#include <algorithm>
#include <utility>

namespace FeatherOS::Desktop
{

namespace
{

AccessResult FromStatus(uint32_t status)
{
    return static_cast<AccessResult>(status);
}

bool Kept(Wire::Opcode opcode)
{
    switch (opcode)
    {
    case Wire::Opcode::RelayAccessNode:
    case Wire::Opcode::RelayAccessChildren:
    case Wire::Opcode::RelayAccessString:
    case Wire::Opcode::RelayAccessRange:
    case Wire::Opcode::RelayAccessDone:
    case Wire::Opcode::Advanced:
    case Wire::Opcode::Captured:
    case Wire::Opcode::Injected:
        return true;
    default:
        return false;
    }
}

uint32_t SerialOf(const Wire::Message& message)
{
    uint32_t serial = 0;
    memcpy(&serial, &message.body, sizeof(serial));
    return serial;
}

// The longest prefix of at most `limit` bytes that ends between two characters.
size_t CutAt(const std::string& text, size_t limit)
{
    size_t at = std::min(text.size(), limit);
    while (at > 0 && at < text.size() && (static_cast<uint8_t>(text[at]) & 0xC0) == 0x80)
    {
        --at;
    }
    return at;
}

} // namespace

const char* AccessResultName(AccessResult result)
{
    switch (result)
    {
    case AccessResult::Ok:
        return "ok";
    case AccessResult::NoSuchNode:
        return "no such node";
    case AccessResult::Refused:
        return "refused";
    case AccessResult::Timeout:
        return "the program did not answer in time";
    case AccessResult::Gone:
        return "the program is gone";
    case AccessResult::Busy:
        return "busy";
    case AccessResult::NoReply:
        return "no reply";
    case AccessResult::Invalid:
        return "an invalid reply";
    case AccessResult::Closed:
        return "the connection is closed";
    }
    return "";
}

WireLink::WireLink(Peer* peer) : m_peer(peer), m_events(Wire::Direction::Events) {}

WireLink::~WireLink() = default;

void WireLink::SetWait(std::function<void()> wait, size_t polls)
{
    m_wait = std::move(wait);
    m_polls = polls;
}

bool WireLink::Open(const char* app_id, int timeout_ms)
{
    m_connection = std::make_unique<Connection>(m_peer);
    return m_connection->Open(app_id, timeout_ms);
}

bool WireLink::Write(const uint8_t* bytes, size_t size)
{
    size_t at = 0;
    size_t spins = 0;
    while (at < size)
    {
        size_t written = 0;
        const Peer::Io io = m_peer->Write(bytes + at, size - at, &written);
        if (io == Peer::Io::Done)
        {
            at += written;
        }
        else if (io == Peer::Io::WouldBlock && ++spins < MaxWriteSpins)
        {
            m_peer->Wait(Peer::Writable, 10);
        }
        else
        {
            m_closed = true;
            return false;
        }
    }
    return true;
}

bool WireLink::Service()
{
    bool moved = false;
    uint8_t buffer[Connection::ReadChunk];
    while (!m_closed)
    {
        size_t count = 0;
        const Peer::Io io = m_peer->Read(buffer, sizeof(buffer), &count);
        if (io == Peer::Io::WouldBlock)
        {
            break;
        }
        if (io != Peer::Io::Done)
        {
            m_closed = true;
            break;
        }
        moved = true;
        size_t at = 0;
        while (at < count)
        {
            const size_t used = m_events.Feed(buffer + at, count - at);
            at += used;
            size_t handled = 0;
            if (!Drain(&handled) || (used == 0 && handled == 0))
            {
                m_closed = true;
                return moved;
            }
        }
    }
    return moved;
}

bool WireLink::Drain(size_t* handled)
{
    Wire::Message message;
    for (;;)
    {
        const Wire::DecodeStatus status = m_events.Next(&message);
        if (status != Wire::DecodeStatus::Ready)
        {
            return status == Wire::DecodeStatus::Need;
        }
        ++*handled;
        if (message.opcode == Wire::Opcode::Ping)
        {
            Send(Wire::Pong{message.body.ping.serial});
        }
        else if (message.opcode == Wire::Opcode::Error)
        {
            m_error = message.body.error.code;
        }
        else if (message.opcode == Wire::Opcode::Output)
        {
            m_output_width = message.body.output.width;
            m_output_height = message.body.output.height;
        }
        else if (Kept(message.opcode))
        {
            if (m_inbox.size() >= MaxInbox)
            {
                m_inbox.pop_front();
            }
            m_inbox.push_back(message);
        }
    }
}

Connection* WireLink::Library()
{
    return m_connection.get();
}

void WireLink::OutputSize(uint32_t* width, uint32_t* height) const
{
    // The handshake's reads may have taken the event, or left it to this wire.
    const bool here = m_output_width != 0 || m_connection == nullptr;
    *width = here ? m_output_width : m_connection->OutputWidth();
    *height = here ? m_output_height : m_connection->OutputHeight();
}

bool WireLink::AwaitOutput()
{
    for (size_t poll = 0;; ++poll)
    {
        uint32_t width = 0;
        uint32_t height = 0;
        OutputSize(&width, &height);
        if (width != 0 && height != 0)
        {
            return true;
        }
        Service();
        if (!Alive() || poll >= m_polls)
        {
            return false;
        }
        if (m_wait)
        {
            m_wait();
        }
    }
}

bool WireLink::Take(Wire::Opcode opcode, uint32_t serial, Wire::Message* out)
{
    for (auto it = m_inbox.begin(); it != m_inbox.end(); ++it)
    {
        if (it->opcode == opcode && SerialOf(*it) == serial)
        {
            *out = *it;
            m_inbox.erase(it);
            return true;
        }
    }
    return false;
}

WireLink::Reply WireLink::Await(Wire::Opcode opcode, uint32_t serial, Wire::Message* out)
{
    for (size_t poll = 0;; ++poll)
    {
        Service();
        if (Take(opcode, serial, out))
        {
            return Reply::Got;
        }
        if (!Alive())
        {
            return Reply::Closed;
        }
        if (poll >= m_polls)
        {
            return Reply::TimedOut;
        }
        if (m_wait)
        {
            m_wait();
        }
    }
}

bool WireLink::Alive() const
{
    return !m_closed && m_error == 0;
}

uint32_t WireLink::ErrorCode() const
{
    return m_error;
}

size_t WireLink::Inbox() const
{
    return m_inbox.size();
}

AccessReader::AccessReader(WireLink& link) : m_link(link) {}

bool AccessReader::Attach(uint32_t flags)
{
    return m_link.Send(Wire::AccessAttach{flags});
}

AccessResult AccessReader::Ask(uint32_t window, AccessRef ref, uint32_t kind, uint32_t a,
                               uint32_t b, Wire::Opcode reply, uint32_t* serial, Wire::Message* out)
{
    if (!m_link.Alive())
    {
        return AccessResult::Closed;
    }
    *serial = ++m_serial;
    const Wire::AccessQuery query{*serial, window, ref.widget, ref.sub, kind, a, b, 0};
    if (!Wire::ValidAccessQuery(query) || !m_link.Send(query))
    {
        return m_link.Alive() ? AccessResult::Invalid : AccessResult::Closed;
    }
    switch (m_link.Await(reply, *serial, out))
    {
    case WireLink::Reply::Got:
        return AccessResult::Ok;
    case WireLink::Reply::TimedOut:
        return AccessResult::NoReply;
    case WireLink::Reply::Closed:
        break;
    }
    return AccessResult::Closed;
}

AccessResult AccessReader::NodeReply(const Wire::AccessNode& body, bool at_point, AccessRef asked,
                                     AccessNodeInfo* out)
{
    if (!Wire::ValidAccessNode(body))
    {
        return AccessResult::Invalid;
    }
    if (body.status != Wire::AccessOk)
    {
        return FromStatus(body.status);
    }
    if (body.child_count > MaxChildTotal || body.widget == 0 ||
        (!at_point && (body.widget != asked.widget || body.sub != asked.sub)))
    {
        return AccessResult::Invalid;
    }
    AccessNodeInfo info;
    info.id = {body.widget, body.sub};
    info.parent = {body.parent_widget, body.parent_sub};
    info.role = body.role;
    info.states = body.states;
    info.actions = body.actions;
    info.x = body.x;
    info.y = body.y;
    info.width = body.width;
    info.height = body.height;
    info.child_count = body.child_count;
    info.set_size = body.set_size;
    info.set_index = body.set_index;
    info.value = body.value;
    info.minimum = body.minimum;
    info.maximum = body.maximum;
    info.step = body.step;
    info.text_length = body.text_length;
    info.caret = body.caret;
    info.anchor = body.anchor;
    info.relation = body.relation;
    info.related = {body.relation_widget, body.relation_sub};
    info.identifier.assign(body.identifier, strnlen(body.identifier, Wire::AccessTextLength));
    *out = std::move(info);
    return AccessResult::Ok;
}

AccessResult AccessReader::Node(uint32_t window, AccessRef ref, AccessNodeInfo* out)
{
    Wire::Message message;
    uint32_t serial = 0;
    const AccessResult asked =
        Ask(window, ref, Wire::QueryNode, 0, 0, Wire::Opcode::RelayAccessNode, &serial, &message);
    return asked != AccessResult::Ok ? asked : NodeReply(message.body.access_node, false, ref, out);
}

AccessResult AccessReader::NodeAtPoint(uint32_t window, uint32_t x, uint32_t y, AccessNodeInfo* out)
{
    Wire::Message message;
    uint32_t serial = 0;
    const AccessResult asked = Ask(window, {}, Wire::QueryNodeAtPoint, x, y,
                                   Wire::Opcode::RelayAccessNode, &serial, &message);
    return asked != AccessResult::Ok ? asked : NodeReply(message.body.access_node, true, {}, out);
}

AccessResult AccessReader::Children(uint32_t window, AccessRef ref, uint32_t first,
                                    AccessChildPage* out)
{
    Wire::Message message;
    uint32_t serial = 0;
    const AccessResult asked = Ask(window, ref, Wire::QueryChildren, first, 0,
                                   Wire::Opcode::RelayAccessChildren, &serial, &message);
    if (asked != AccessResult::Ok)
    {
        return asked;
    }
    const Wire::AccessChildren& body = message.body.access_children;
    if (!Wire::ValidAccessChildren(body))
    {
        return AccessResult::Invalid;
    }
    if (body.status != Wire::AccessOk)
    {
        return FromStatus(body.status);
    }
    if (body.first != first || body.total > MaxChildTotal)
    {
        return AccessResult::Invalid;
    }
    AccessChildPage page;
    page.first = body.first;
    page.total = body.total;
    for (uint32_t index = 0; index < body.count; ++index)
    {
        if (body.children[index].widget == 0)
        {
            return AccessResult::Invalid;
        }
        page.children.push_back({body.children[index].widget, body.children[index].sub});
    }
    *out = std::move(page);
    return AccessResult::Ok;
}

AccessResult AccessReader::String(uint32_t window, AccessRef ref, uint32_t kind, uint32_t offset,
                                  std::string* piece, uint32_t* total)
{
    Wire::Message message;
    uint32_t serial = 0;
    const AccessResult asked = Ask(window, ref, Wire::QueryString, kind, offset,
                                   Wire::Opcode::RelayAccessString, &serial, &message);
    if (asked != AccessResult::Ok)
    {
        return asked;
    }
    const Wire::AccessString& body = message.body.access_string;
    if (!Wire::ValidAccessString(body))
    {
        return AccessResult::Invalid;
    }
    if (body.status != Wire::AccessOk)
    {
        return FromStatus(body.status);
    }
    if (body.kind != kind || body.offset != offset)
    {
        return AccessResult::Invalid;
    }
    piece->assign(body.text, strnlen(body.text, Wire::AccessTextLength));
    *total = body.total;
    return AccessResult::Ok;
}

AccessResult AccessReader::WholeString(uint32_t window, AccessRef ref, uint32_t kind, size_t limit,
                                       std::string* out, uint32_t* total_out)
{
    std::string text;
    uint32_t total = 0;
    uint32_t offset = 0;
    do
    {
        std::string piece;
        const AccessResult result = String(window, ref, kind, offset, &piece, &total);
        if (result != AccessResult::Ok)
        {
            return result;
        }
        if (piece.empty() && offset < total)
        {
            return AccessResult::Invalid;
        }
        text += piece;
        offset += static_cast<uint32_t>(piece.size());
    } while (offset < total && text.size() < limit);
    if (text.size() > limit)
    {
        text.resize(CutAt(text, limit));
    }
    *out = std::move(text);
    if (total_out != nullptr)
    {
        *total_out = total;
    }
    return AccessResult::Ok;
}

namespace
{

AccessResult RangeReply(const Wire::AccessRange& body, AccessRangeInfo* out)
{
    if (!Wire::ValidAccessRange(body))
    {
        return AccessResult::Invalid;
    }
    if (body.status != Wire::AccessOk)
    {
        return FromStatus(body.status);
    }
    AccessRangeInfo info;
    info.begin = body.begin;
    info.end = body.end;
    for (uint32_t index = 0; index < body.count; ++index)
    {
        const Wire::AccessRectangle& rectangle = body.rectangles[index];
        info.rectangles.push_back({rectangle.x, rectangle.y, rectangle.width, rectangle.height});
    }
    *out = std::move(info);
    return AccessResult::Ok;
}

} // namespace

AccessResult AccessReader::Rectangles(uint32_t window, AccessRef ref, uint32_t begin, uint32_t end,
                                      AccessRangeInfo* out)
{
    Wire::Message message;
    uint32_t serial = 0;
    const AccessResult asked = Ask(window, ref, Wire::QueryRectangles, begin, end,
                                   Wire::Opcode::RelayAccessRange, &serial, &message);
    return asked != AccessResult::Ok ? asked : RangeReply(message.body.access_range, out);
}

AccessResult AccessReader::UnitRange(uint32_t window, AccessRef ref, uint32_t unit, uint32_t offset,
                                     AccessRangeInfo* out)
{
    Wire::Message message;
    uint32_t serial = 0;
    const AccessResult asked = Ask(window, ref, Wire::QueryUnitRange, unit, offset,
                                   Wire::Opcode::RelayAccessRange, &serial, &message);
    return asked != AccessResult::Ok ? asked : RangeReply(message.body.access_range, out);
}

AccessResult AccessReader::Action(uint32_t window, AccessRef ref, uint32_t action, int32_t value,
                                  const std::string& text)
{
    if (!m_link.Alive())
    {
        return AccessResult::Closed;
    }
    Wire::AccessAction body = {};
    body.serial = ++m_serial;
    body.window = window;
    body.widget = ref.widget;
    body.sub = ref.sub;
    body.action = action;
    body.value = static_cast<uint32_t>(value);
    // A text that does not fit is not cut: an action that sets half a value is worse than none.
    if (text.size() >= Wire::AccessTextLength)
    {
        return AccessResult::Invalid;
    }
    memcpy(body.text, text.data(), text.size());
    if (!Wire::ValidAccessAction(body))
    {
        return AccessResult::Invalid;
    }
    if (!m_link.Send(body))
    {
        return AccessResult::Closed;
    }
    Wire::Message message;
    switch (m_link.Await(Wire::Opcode::RelayAccessDone, body.serial, &message))
    {
    case WireLink::Reply::Got:
        break;
    case WireLink::Reply::TimedOut:
        return AccessResult::NoReply;
    case WireLink::Reply::Closed:
        return AccessResult::Closed;
    }
    const Wire::AccessDone& done = message.body.access_done;
    return Wire::ValidAccessDone(done) ? FromStatus(done.status) : AccessResult::Invalid;
}

TesterClock::TesterClock(WireLink& link) : m_link(link) {}

bool TesterClock::Advance(uint32_t milliseconds, Wire::Advanced* answer)
{
    m_failure = AccessResult::Closed;
    const Wire::Advance request{++m_serial, milliseconds};
    if (!m_link.Alive() || !Wire::ValidAdvance(request))
    {
        m_failure = m_link.Alive() ? AccessResult::Invalid : AccessResult::Closed;
        return false;
    }
    if (!m_link.Send(request))
    {
        return false;
    }
    Wire::Message message;
    switch (m_link.Await(Wire::Opcode::Advanced, request.serial, &message))
    {
    case WireLink::Reply::Got:
        break;
    case WireLink::Reply::TimedOut:
        m_failure = AccessResult::NoReply;
        return false;
    case WireLink::Reply::Closed:
        return false;
    }
    const Wire::Advanced& body = message.body.advanced;
    const int64_t now = static_cast<int64_t>((uint64_t{body.now_high} << 32) | body.now_low);
    if (!Wire::ValidAdvanced(body) || now < m_now)
    {
        m_failure = AccessResult::Invalid;
        return false;
    }
    m_now = now;
    *answer = body;
    m_failure = body.status == Wire::AdvanceDone ? AccessResult::Ok : AccessResult::Refused;
    return body.status == Wire::AdvanceDone;
}

int64_t TesterClock::Now() const
{
    return m_now;
}

AccessResult TesterClock::Failure() const
{
    return m_failure;
}

TesterInput::TesterInput(WireLink& link) : m_link(link) {}

AccessResult TesterInput::Send(Wire::InjectKey key, uint32_t* status)
{
    key.serial = ++m_serial;
    return Exchange(Wire::ValidInjectKey(key) && m_link.Send(key), status);
}

AccessResult TesterInput::Send(Wire::InjectPointer pointer, uint32_t* status)
{
    pointer.serial = ++m_serial;
    return Exchange(Wire::ValidInjectPointer(pointer) && m_link.Send(pointer), status);
}

AccessResult TesterInput::Exchange(bool sent, uint32_t* status)
{
    if (!sent)
    {
        return m_link.Alive() ? AccessResult::Invalid : AccessResult::Closed;
    }
    Wire::Message message;
    switch (m_link.Await(Wire::Opcode::Injected, m_serial, &message))
    {
    case WireLink::Reply::Got:
        break;
    case WireLink::Reply::TimedOut:
        return AccessResult::NoReply;
    case WireLink::Reply::Closed:
        return m_link.ErrorCode() == static_cast<uint32_t>(Wire::ErrorCode::NotPermitted)
                   ? AccessResult::Refused
                   : AccessResult::Closed;
    }
    if (!Wire::ValidInjected(message.body.injected))
    {
        return AccessResult::Invalid;
    }
    *status = message.body.injected.status;
    return AccessResult::Ok;
}

TesterCamera::TesterCamera(WireLink& link) : m_link(link) {}

TesterCamera::~TesterCamera()
{
    if (m_link.Library() != nullptr)
    {
        m_link.Library()->DestroyCaptureBuffer(&m_buffer);
    }
}

uint32_t* TesterCamera::Pixels() const
{
    return m_buffer.pixels;
}

AccessResult TesterCamera::Take(const Wire::Capture& what, Wire::Captured* answer)
{
    *answer = {};
    const auto lost = [this](AccessResult otherwise)
    {
        if (m_link.ErrorCode() == static_cast<uint32_t>(Wire::ErrorCode::NotPermitted))
        {
            return AccessResult::Refused;
        }
        return m_link.Alive() ? otherwise : AccessResult::Closed;
    };
    Connection* library = m_link.Library();
    if (library == nullptr || !m_link.AwaitOutput())
    {
        return lost(AccessResult::NoReply);
    }
    uint32_t width = 0;
    uint32_t height = 0;
    m_link.OutputSize(&width, &height);
    library->DestroyCaptureBuffer(&m_buffer);
    if (!library->CreateCaptureBuffer(width, height, &m_buffer) ||
        !library->Capture(++m_serial, m_buffer.number, what) ||
        !library->Flush(Connection::DefaultOpenTimeoutMs))
    {
        return lost(AccessResult::Invalid);
    }
    Wire::Message message;
    if (m_link.Await(Wire::Opcode::Captured, m_serial, &message) != WireLink::Reply::Got)
    {
        return lost(AccessResult::NoReply);
    }
    *answer = message.body.captured;
    if (!Wire::ValidCaptured(*answer) ||
        (answer->status == Wire::CaptureDone &&
         uint64_t{answer->width} * answer->height * sizeof(uint32_t) > m_buffer.bytes))
    {
        return AccessResult::Invalid;
    }
    return AccessResult::Ok;
}

} // namespace FeatherOS::Desktop
