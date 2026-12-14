#include "user/desktop/compositor/server.h"

#include "user/desktop/wire/encoder.h"
#include "user/ui/semantic.h"
#include "user/ui/tokens.h"

#include <string.h>

#include <algorithm>
#include <string>

// The accessibility protocol of the server (design M42 1.15, ui-text-accessibility.md 2.3): one
// reader, window 0 answered here, every other window relayed to its app. No message reads a
// pixel, a key or a value: the strings of window 0 are titles the app gave, and the apps' replies
// pass through checked and clamped.

namespace FeatherOS::Desktop
{

using Wire::ErrorCode;

static_assert(Wire::MaxAccessRole == static_cast<uint32_t>(UI::Role::Canvas));
static_assert(Wire::AccessStateBits == (UI::Mask(UI::State::Composing) << 1) - 1);
static_assert(Wire::AccessActionBits == (UI::Mask(UI::Action::Reveal) << 1) - 1);
static_assert(Wire::MaxAccessRelation == static_cast<uint32_t>(UI::Relation::ErrorMessage));

namespace
{

constexpr uint32_t ZeroRoot = Wire::AccessZeroDesktop;
constexpr uint32_t ZeroWindow = Wire::AccessZeroWindow;
constexpr uint32_t ZeroClose = Wire::AccessZeroClose;
constexpr uint32_t ZeroMinimize = Wire::AccessZeroMinimize;
constexpr uint32_t ZeroMaximize = Wire::AccessZeroMaximize;
constexpr uint32_t ZeroContent = Wire::AccessZeroContent;
constexpr uint32_t ZeroLayer = Wire::AccessZeroLayer;
constexpr uint32_t ZeroPopup = Wire::AccessZeroPopup;

constexpr uint32_t BaseStates = UI::Mask(UI::State::Enabled) | UI::Mask(UI::State::Visible);
// The strings of a message hold 255 bytes and a closing zero.
constexpr size_t MaxChunk = Wire::AccessTextLength - 1;
constexpr uint32_t RingBorder = 2;

bool Contains(const Graphics::Rectangle& rectangle, int64_t x, int64_t y)
{
    return rectangle.width > 0 && rectangle.height > 0 && x >= rectangle.x && y >= rectangle.y &&
           x < int64_t{rectangle.x} + rectangle.width &&
           y < int64_t{rectangle.y} + rectangle.height;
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

struct AccessZeroEntry
{
    uint32_t widget;
    uint32_t sub;
    int parent;
    UI::Role role;
    std::string name;
    uint32_t states;
    uint32_t actions;
    Graphics::Rectangle bounds;
    bool popup;
    // The client's app id for a window (its title is the name); empty for the rest.
    std::string description;
};

namespace
{

size_t ChildCount(const std::vector<AccessZeroEntry>& nodes, size_t of)
{
    size_t count = 0;
    for (const AccessZeroEntry& node : nodes)
    {
        count += node.parent == static_cast<int>(of) ? 1 : 0;
    }
    return count;
}

Wire::AccessNode Describe(const std::vector<AccessZeroEntry>& nodes, size_t at)
{
    const AccessZeroEntry& entry = nodes[at];
    Wire::AccessNode body = {};
    body.status = Wire::AccessOk;
    body.widget = entry.widget;
    body.sub = entry.sub;
    if (entry.parent >= 0)
    {
        body.parent_widget = nodes[static_cast<size_t>(entry.parent)].widget;
        body.parent_sub = nodes[static_cast<size_t>(entry.parent)].sub;
    }
    body.role = static_cast<uint32_t>(entry.role);
    body.states = entry.states;
    body.actions = entry.actions;
    body.x = entry.bounds.x;
    body.y = entry.bounds.y;
    body.width = entry.bounds.width;
    body.height = entry.bounds.height;
    body.child_count = static_cast<uint32_t>(ChildCount(nodes, at));
    body.caret = Wire::AccessNone;
    body.anchor = Wire::AccessNone;
    if (entry.popup && entry.parent >= 0)
    {
        body.relation = static_cast<uint32_t>(UI::Relation::PopupOf);
        body.relation_widget = body.parent_widget;
        body.relation_sub = body.parent_sub;
    }
    return body;
}

size_t FindEntry(const std::vector<AccessZeroEntry>& nodes, uint32_t widget, uint32_t sub)
{
    for (size_t at = 0; at < nodes.size(); ++at)
    {
        if (nodes[at].widget == widget && nodes[at].sub == sub)
        {
            return at;
        }
    }
    return nodes.size();
}

} // namespace

bool Server::AccessReachable(const Surf* surf) const
{
    if (surf->client == nullptr || !surf->client->greeted || surf->client->doomed ||
        surf->client->tearing || surf->ended || !surf->mapped || surf->current == nullptr)
    {
        return false;
    }
    return !Closed() || IsLockSurface(surf->id);
}

void Server::BuildZero(std::vector<AccessZeroEntry>* nodes) const
{
    nodes->clear();
    nodes->push_back({ZeroRoot,
                      0,
                      -1,
                      UI::Role::Pane,
                      "Desktop",
                      BaseStates,
                      0,
                      {0, 0, m_output_width, m_output_height},
                      false,
                      std::string()});
    std::map<SurfaceId, size_t> placed;
    const auto bounds = [](const Surf* surf)
    {
        return Graphics::Rectangle{surf->x, surf->y, static_cast<int32_t>(surf->current->width),
                                   static_cast<int32_t>(surf->current->height)};
    };
    if (!Closed())
    {
        std::vector<AccessWindow> windows;
        if (m_observer == nullptr || !m_observer->AccessWindows(&windows))
        {
            windows.clear();
            for (const auto& entry : m_surfaces)
            {
                const Surf* surf = entry.second;
                if (surf->role == Wire::RoleWindow && surf->mapped && surf->current != nullptr)
                {
                    AccessWindow window;
                    window.surface = surf->id;
                    window.focused = surf->id == m_focused;
                    window.frame = bounds(surf);
                    windows.push_back(window);
                }
            }
        }
        for (const AccessWindow& window : windows)
        {
            const Surf* surf = FindById(window.surface);
            if (surf == nullptr || surf->role != Wire::RoleWindow || !AccessReachable(surf) ||
                placed.count(surf->id) != 0)
            {
                continue;
            }
            uint32_t states = UI::Mask(UI::State::Enabled) | UI::Mask(UI::State::Focusable) |
                              (window.hidden ? 0 : UI::Mask(UI::State::Visible)) |
                              (window.focused ? UI::Mask(UI::State::Focused) : 0);
            const int self = static_cast<int>(nodes->size());
            placed[surf->id] = nodes->size();
            nodes->push_back({ZeroWindow, surf->id, 0, UI::Role::Window,
                              surf->title[0] != 0 ? surf->title : surf->client->app_id, states,
                              UI::Mask(UI::Action::Focus) | UI::Mask(UI::Action::Dismiss),
                              window.frame, false, surf->client->app_id});
            const struct
            {
                uint32_t widget;
                const char* name;
                const Graphics::Rectangle* rectangle;
            } buttons[] = {{ZeroClose, "Close", &window.close},
                           {ZeroMinimize, "Minimize", &window.minimize},
                           {ZeroMaximize, "Maximize", &window.maximize}};
            for (const auto& button : buttons)
            {
                if (button.rectangle->width > 0 && button.rectangle->height > 0)
                {
                    nodes->push_back({button.widget, surf->id, self, UI::Role::Button, button.name,
                                      BaseStates | UI::Mask(UI::State::Focusable),
                                      UI::Mask(UI::Action::Press), *button.rectangle, false,
                                      std::string()});
                }
            }
            nodes->push_back({ZeroContent, surf->id, self, UI::Role::Canvas, "", BaseStates, 0,
                              bounds(surf), false, std::string()});
        }
    }
    std::vector<LayerInfo> layers;
    LayersOf(&layers);
    const SurfaceId modal = ModalLayer();
    for (const LayerInfo& layer : layers)
    {
        const Surf* surf = FindById(layer.surface);
        if (surf == nullptr || !AccessReachable(surf) || placed.count(surf->id) != 0)
        {
            continue;
        }
        placed[surf->id] = nodes->size();
        nodes->push_back({ZeroLayer, surf->id, 0,
                          layer.layer == Wire::LayerBar ? UI::Role::MenuBar : UI::Role::Pane,
                          surf->client->app_id,
                          BaseStates | (surf->id == modal ? UI::Mask(UI::State::Modal) : 0), 0,
                          layer.box, false, std::string()});
    }
    // A popup's number is above its parent's, so one pass places a chain.
    for (const auto& entry : m_surfaces)
    {
        const Surf* surf = entry.second;
        if (!IsPopup(surf) || !AccessReachable(surf))
        {
            continue;
        }
        const auto parent = placed.find(surf->parent);
        if (parent == placed.end())
        {
            continue;
        }
        placed[surf->id] = nodes->size();
        nodes->push_back({ZeroPopup, surf->id, static_cast<int>(parent->second),
                          surf->role == Wire::RoleTooltip ? UI::Role::Tooltip : UI::Role::Menu, "",
                          BaseStates, 0, bounds(surf), true, std::string()});
    }
}

template <typename Body> void Server::ToReader(const Body& body)
{
    Client* reader = FindClient(m_reader);
    // Half the queue stays for the reader's other traffic: one that does not read loses answers,
    // never its connection (rule 10).
    if (reader == nullptr || reader->doomed || reader->out.size() > Wire::MaxQueuedOutput / 2)
    {
        return;
    }
    uint8_t message[Wire::MaxMessageSize];
    const size_t size = Wire::EncodeRelayed(0, body, message, sizeof(message));
    if (size != 0)
    {
        Append(reader, Body::EventOp, 0, message, size);
    }
}

void Server::ReplyToReader(AccessRelay::Reply kind, uint32_t serial, uint32_t status)
{
    switch (kind)
    {
    case AccessRelay::Reply::Node:
    {
        Wire::AccessNode body = {};
        body.serial = serial;
        body.status = status;
        ToReader(body);
        break;
    }
    case AccessRelay::Reply::Children:
    {
        Wire::AccessChildren body = {};
        body.serial = serial;
        body.status = status;
        ToReader(body);
        break;
    }
    case AccessRelay::Reply::String:
    {
        Wire::AccessString body = {};
        body.serial = serial;
        body.status = status;
        ToReader(body);
        break;
    }
    case AccessRelay::Reply::Range:
    {
        Wire::AccessRange body = {};
        body.serial = serial;
        body.status = status;
        ToReader(body);
        break;
    }
    case AccessRelay::Reply::Done:
    {
        Wire::AccessDone body = {};
        body.serial = serial;
        body.status = status;
        ToReader(body);
        break;
    }
    }
}

namespace
{

AccessRelay::Reply ReplyOf(uint32_t query_kind)
{
    switch (query_kind)
    {
    case Wire::QueryChildren:
        return AccessRelay::Reply::Children;
    case Wire::QueryString:
        return AccessRelay::Reply::String;
    case Wire::QueryRectangles:
    case Wire::QueryUnitRange:
        return AccessRelay::Reply::Range;
    default:
        return AccessRelay::Reply::Node;
    }
}

} // namespace

void Server::SendAccessState(Client* client)
{
    if (m_reader == 0 || client->id == m_reader || !client->greeted)
    {
        return;
    }
    Wire::AccessState state = {};
    state.flags =
        Wire::AccessQueriesMayCome |
        ((m_reader_flags & Wire::AccessAttachTree) != 0 ? Wire::AccessSendFocusEvents : 0);
    TellAccessState(client, state);
}

void Server::TellAccessState(Client* client, const Wire::AccessState& state)
{
    uint8_t message[Wire::MaxMessageSize];
    const size_t size = Wire::Encode(0, state, message, sizeof(message));
    if (size != 0)
    {
        Append(client, Wire::Opcode::AccessState, 0, message, size);
    }
}

Server::Fault Server::OnAccessAttach(Client* client, const Wire::AccessAttach& attach)
{
    if (!Wire::ValidAccessAttach(attach))
    {
        return Failure(ErrorCode::BadMessage, "bad access attach");
    }
    if (m_reader != 0 && m_reader != client->id)
    {
        return Failure(ErrorCode::NotPermitted, "a reader is attached");
    }
    const bool changed = m_reader == 0 || m_reader_flags != attach.flags;
    m_reader = client->id;
    m_reader_flags = attach.flags;
    if ((attach.flags & Wire::AccessAttachHighlight) == 0)
    {
        HideRing();
        m_ring_wanted = false;
    }
    if (changed)
    {
        for (const auto& entry : m_clients)
        {
            SendAccessState(entry.second.get());
        }
    }
    return Fault();
}

void Server::DropReader()
{
    m_reader = 0;
    m_reader_flags = 0;
    m_ring_wanted = false;
    HideRing();
    m_access.Clear();
    Wire::AccessState state = {};
    for (const auto& entry : m_clients)
    {
        if (entry.second->greeted && !entry.second->tearing)
        {
            TellAccessState(entry.second.get(), state);
        }
    }
}

Server::Fault Server::OnAccessQuery(Client* client, const Wire::AccessQuery& query)
{
    if (!Wire::ValidAccessQuery(query))
    {
        return Failure(ErrorCode::BadMessage, "bad access query");
    }
    if (client->id != m_reader || (m_reader_flags & Wire::AccessAttachTree) == 0)
    {
        return Failure(ErrorCode::NotPermitted, "not attached for the tree");
    }
    if (query.window == 0)
    {
        AnswerZeroQuery(query);
        return Fault();
    }
    const AccessRelay::Reply reply = ReplyOf(query.kind);
    Surf* surf = FindById(query.window);
    if (surf == nullptr || !AccessReachable(surf))
    {
        ReplyToReader(reply, query.serial, Wire::AccessNoSuchNode);
        return Fault();
    }
    uint32_t serial = 0;
    switch (m_access.Begin(surf->client->id, surf->id, query.serial, reply, m_now, &serial))
    {
    case AccessRelay::Start::ReaderFull:
    case AccessRelay::Start::AppFull:
        ReplyToReader(reply, query.serial, Wire::AccessBusy);
        return Fault();
    case AccessRelay::Start::Ok:
        break;
    }
    Wire::AccessQuery forwarded = query;
    forwarded.serial = serial;
    forwarded.window = surf->number;
    uint8_t message[Wire::MaxMessageSize];
    const size_t size = Wire::EncodeRelayed(surf->number, forwarded, message, sizeof(message));
    if (size == 0 || !Append(surf->client, Wire::AccessQuery::EventOp, surf->number, message, size))
    {
        AccessRelay::Pending dropped;
        m_access.Match(surf->client->id, surf->id, serial, reply, &dropped);
        ReplyToReader(reply, query.serial, Wire::AccessGone);
    }
    return Fault();
}

Server::Fault Server::OnAccessAction(Client* client, const Wire::AccessAction& action)
{
    if (!Wire::ValidAccessAction(action))
    {
        return Failure(ErrorCode::BadMessage, "bad access action");
    }
    if (client->id != m_reader || (m_reader_flags & Wire::AccessAttachTree) == 0)
    {
        return Failure(ErrorCode::NotPermitted, "not attached for the tree");
    }
    if (action.window == 0)
    {
        AnswerZeroAction(action);
        return Fault();
    }
    Surf* surf = FindById(action.window);
    if (surf == nullptr || !AccessReachable(surf))
    {
        ReplyToReader(AccessRelay::Reply::Done, action.serial, Wire::AccessNoSuchNode);
        return Fault();
    }
    // folder-grants.md D8: the Full Disk Access dialog is answered at a device only.
    if (GuardOf(surf->id) != nullptr)
    {
        ReplyToReader(AccessRelay::Reply::Done, action.serial, Wire::AccessRefused);
        return Fault();
    }
    uint32_t serial = 0;
    if (m_access.Begin(surf->client->id, surf->id, action.serial, AccessRelay::Reply::Done, m_now,
                       &serial) != AccessRelay::Start::Ok)
    {
        ReplyToReader(AccessRelay::Reply::Done, action.serial, Wire::AccessBusy);
        return Fault();
    }
    Wire::AccessAction forwarded = action;
    forwarded.serial = serial;
    forwarded.window = surf->number;
    uint8_t message[Wire::MaxMessageSize];
    const size_t size = Wire::EncodeRelayed(surf->number, forwarded, message, sizeof(message));
    if (size == 0 ||
        !Append(surf->client, Wire::AccessAction::EventOp, surf->number, message, size))
    {
        AccessRelay::Pending dropped;
        m_access.Match(surf->client->id, surf->id, serial, AccessRelay::Reply::Done, &dropped);
        ReplyToReader(AccessRelay::Reply::Done, action.serial, Wire::AccessGone);
    }
    return Fault();
}

void Server::AnswerZeroQuery(const Wire::AccessQuery& query)
{
    std::vector<AccessZeroEntry> nodes;
    BuildZero(&nodes);
    const size_t at = FindEntry(nodes, query.widget, query.sub);
    const bool known = at < nodes.size();
    switch (query.kind)
    {
    case Wire::QueryNode:
        if (!known)
        {
            ReplyToReader(AccessRelay::Reply::Node, query.serial, Wire::AccessNoSuchNode);
            return;
        }
        {
            Wire::AccessNode body = Describe(nodes, at);
            body.serial = query.serial;
            ToReader(body);
        }
        return;
    case Wire::QueryChildren:
    {
        if (!known)
        {
            ReplyToReader(AccessRelay::Reply::Children, query.serial, Wire::AccessNoSuchNode);
            return;
        }
        Wire::AccessChildren body = {};
        body.serial = query.serial;
        body.first = query.a;
        uint32_t total = 0;
        for (size_t child = 0; child < nodes.size(); ++child)
        {
            if (nodes[child].parent != static_cast<int>(at))
            {
                continue;
            }
            if (total >= query.a && body.count < Wire::MaxAccessChildren)
            {
                body.children[body.count++] = {nodes[child].widget, nodes[child].sub};
            }
            ++total;
        }
        if (query.a > total)
        {
            ReplyToReader(AccessRelay::Reply::Children, query.serial, Wire::AccessRefused);
            return;
        }
        body.total = total;
        ToReader(body);
        return;
    }
    case Wire::QueryString:
    {
        if (!known)
        {
            ReplyToReader(AccessRelay::Reply::String, query.serial, Wire::AccessNoSuchNode);
            return;
        }
        const std::string& source =
            query.a == Wire::StringName
                ? nodes[at].name
                : (query.a == Wire::StringDescription ? nodes[at].description : std::string());
        const std::string text = source.substr(0, CutAt(source, MaxChunk));
        if (query.b > text.size())
        {
            ReplyToReader(AccessRelay::Reply::String, query.serial, Wire::AccessRefused);
            return;
        }
        Wire::AccessString body = {};
        body.serial = query.serial;
        body.kind = query.a;
        body.offset = query.b;
        body.total = static_cast<uint32_t>(text.size());
        memcpy(body.text, text.data() + query.b, text.size() - query.b);
        ToReader(body);
        return;
    }
    case Wire::QueryNodeAtPoint:
    {
        size_t hit = 0;
        for (size_t index = nodes.size(); index > 1; --index)
        {
            bool shown = true;
            for (int at_node = static_cast<int>(index - 1); at_node > 0;
                 at_node = nodes[static_cast<size_t>(at_node)].parent)
            {
                shown = shown && (nodes[static_cast<size_t>(at_node)].states &
                                  UI::Mask(UI::State::Visible)) != 0;
            }
            if (shown && Contains(nodes[index - 1].bounds, query.a, query.b))
            {
                hit = index - 1;
                break;
            }
        }
        Wire::AccessNode body = Describe(nodes, hit);
        body.serial = query.serial;
        ToReader(body);
        return;
    }
    default:
        ReplyToReader(AccessRelay::Reply::Range, query.serial, Wire::AccessRefused);
        return;
    }
}

void Server::AnswerZeroAction(const Wire::AccessAction& action)
{
    std::vector<AccessZeroEntry> nodes;
    BuildZero(&nodes);
    const size_t at = FindEntry(nodes, action.widget, action.sub);
    if (at >= nodes.size())
    {
        ReplyToReader(AccessRelay::Reply::Done, action.serial, Wire::AccessNoSuchNode);
        return;
    }
    const AccessZeroEntry& entry = nodes[at];
    const uint32_t wanted = action.action;
    if (wanted == 0 || (wanted & (wanted - 1)) != 0 || (wanted & entry.actions) == 0)
    {
        ReplyToReader(AccessRelay::Reply::Done, action.serial, Wire::AccessRefused);
        return;
    }
    Wire::ShellAction act = {};
    act.window = entry.sub;
    switch (entry.widget)
    {
    case ZeroWindow:
        act.action =
            wanted == UI::Mask(UI::Action::Focus) ? Wire::ActionActivate : Wire::ActionClose;
        break;
    case ZeroClose:
        act.action = Wire::ActionClose;
        break;
    case ZeroMinimize:
        act.action = Wire::ActionMinimize;
        break;
    default:
        act.action = Wire::ActionSnap;
        act.value = static_cast<uint32_t>(Wm::Zone::Max);
        break;
    }
    // The minimize button of a minimized window restores it.
    if (entry.widget == ZeroMinimize)
    {
        const size_t window = FindEntry(nodes, ZeroWindow, entry.sub);
        if (window < nodes.size() && (nodes[window].states & UI::Mask(UI::State::Visible)) == 0)
        {
            act.action = Wire::ActionRestore;
        }
    }
    if (act.action == Wire::ActionActivate)
    {
        if (const Surf* surf = FindById(act.window); surf != nullptr)
        {
            surf->client->asked_at = m_now;
        }
    }
    if (m_observer != nullptr)
    {
        m_observer->ShellActed(act);
    }
    ReplyToReader(AccessRelay::Reply::Done, action.serial, Wire::AccessOk);
}

Server::Fault Server::OnAccessHighlight(Client* client, const Wire::AccessHighlight& highlight)
{
    if (!Wire::ValidAccessHighlight(highlight))
    {
        return Failure(ErrorCode::BadMessage, "bad access highlight");
    }
    if (client->id != m_reader || (m_reader_flags & Wire::AccessAttachHighlight) == 0)
    {
        return Failure(ErrorCode::NotPermitted, "not attached for the highlight");
    }
    m_ring_wanted = highlight.width != 0;
    m_ring_window = highlight.window;
    m_ring_request = {highlight.x, highlight.y, highlight.width, highlight.height};
    UpdateRing();
    return Fault();
}

// A reader is attached with Highlight, the window is reachable, and the part of the rectangle that
// lies in the window is not empty: the ring draws there; else it is gone (rule 9, I20).
void Server::UpdateRing()
{
    Graphics::Rectangle area = {0, 0, 0, 0};
    if (m_ring_wanted && m_reader != 0)
    {
        int32_t across = m_output_width;
        int32_t down = m_output_height;
        int32_t origin_x = 0;
        int32_t origin_y = 0;
        bool usable = true;
        if (m_ring_window != 0)
        {
            const Surf* surf = FindById(m_ring_window);
            usable = surf != nullptr && AccessReachable(surf);
            if (usable)
            {
                across = static_cast<int32_t>(surf->current->width);
                down = static_cast<int32_t>(surf->current->height);
                origin_x = surf->x;
                origin_y = surf->y;
            }
        }
        if (usable)
        {
            int32_t x = m_ring_request.x;
            int32_t y = m_ring_request.y;
            int32_t width = m_ring_request.width;
            int32_t height = m_ring_request.height;
            ClampToSurface(static_cast<uint32_t>(across), static_cast<uint32_t>(down), &x, &y,
                           &width, &height);
            area = {static_cast<int32_t>(
                        std::clamp<int64_t>(int64_t{origin_x} + x, -INT32_MAX / 2, INT32_MAX / 2)),
                    static_cast<int32_t>(
                        std::clamp<int64_t>(int64_t{origin_y} + y, -INT32_MAX / 2, INT32_MAX / 2)),
                    width, height};
        }
    }
    if (area.width <= 0 || area.height <= 0)
    {
        HideRing();
        return;
    }
    const UI::ThemeId id = m_theme <= static_cast<uint32_t>(UI::ThemeId::ContrastLight)
                               ? static_cast<UI::ThemeId>(m_theme)
                               : UI::ThemeId::Dusk;
    const UI::Theme theme = UI::WithAccent(UI::BaseTheme(id), static_cast<UI::AccentId>(m_accent));
    const int32_t scaled =
        std::max<int32_t>(1, static_cast<int32_t>((RingBorder * m_scale + 500) / 1000));
    const int32_t border =
        scaled + (theme.family == UI::Family::HighContrast ? UI::ContrastBorderWidth : 0);
    const bool same = m_ring_node != 0 && m_ring_shown.x == area.x && m_ring_shown.y == area.y &&
                      m_ring_shown.width == area.width && m_ring_shown.height == area.height &&
                      m_ring_color == theme.focus && m_ring_border == border;
    if (same)
    {
        return;
    }
    if (m_ring_node == 0)
    {
        m_ring_node = m_scene->Add(Layer::Overlay);
        m_scene->SetInput(m_ring_node, false);
    }
    m_ring_shown = area;
    m_ring_color = theme.focus;
    m_ring_border = border;
    m_ring.Set(area.width, area.height, border, theme.focus);
    m_scene->SetPainter(m_ring_node, nullptr, 0, 0);
    m_scene->SetPosition(m_ring_node, area.x, area.y);
    m_scene->SetPainter(m_ring_node, &m_ring, area.width, area.height);
    m_scene->SetVisible(m_ring_node, true);
}

void Server::HideRing()
{
    if (m_ring_node != 0)
    {
        m_scene->SetPainter(m_ring_node, nullptr, 0, 0);
        m_scene->Remove(m_ring_node);
        m_ring_node = 0;
    }
    m_ring_shown = {0, 0, 0, 0};
}

Server::Fault Server::MatchAccessReply(Client* client, uint32_t object, uint32_t serial,
                                       AccessRelay::Reply kind, Surf** surf,
                                       AccessRelay::Pending* pending, bool* matched)
{
    *matched = false;
    // With no reader nothing waits, and a late reply is no fault of the app's.
    if (m_reader == 0)
    {
        return Fault();
    }
    *surf = FindSurf(*client, object);
    if (*surf == nullptr || !m_access.Match(client->id, (*surf)->id, serial, kind, pending))
    {
        if (*surf != nullptr && m_access.Late(client->id, (*surf)->id, serial))
        {
            return Fault();
        }
        return m_access.Unmatched(client->id)
                   ? Failure(ErrorCode::BadMessage, "a reply nobody waits for")
                   : Fault();
    }
    // Asked before the screen closed: the content of a window must not reach the reader now.
    if (!AccessReachable(*surf))
    {
        ReplyToReader(pending->reply, pending->reader_serial, Wire::AccessNoSuchNode);
        return Fault();
    }
    *matched = true;
    return Fault();
}

Server::Fault Server::OnAccessNode(Client* client, uint32_t object, Wire::AccessNode node)
{
    if (!Wire::ValidAccessNode(node))
    {
        return Failure(ErrorCode::BadMessage, "bad access node");
    }
    Surf* surf = nullptr;
    AccessRelay::Pending pending = {};
    bool matched = false;
    const Fault fault = MatchAccessReply(client, object, node.serial, AccessRelay::Reply::Node,
                                         &surf, &pending, &matched);
    if (fault.failed || !matched)
    {
        return fault;
    }
    node.serial = pending.reader_serial;
    ClampToSurface(surf->current != nullptr ? surf->current->width : 0,
                   surf->current != nullptr ? surf->current->height : 0, &node.x, &node.y,
                   &node.width, &node.height);
    ToReader(node);
    return Fault();
}

Server::Fault Server::OnAccessChildren(Client* client, uint32_t object,
                                       const Wire::AccessChildren& children)
{
    if (!Wire::ValidAccessChildren(children))
    {
        return Failure(ErrorCode::BadMessage, "bad access children");
    }
    Surf* surf = nullptr;
    AccessRelay::Pending pending = {};
    bool matched = false;
    const Fault fault = MatchAccessReply(client, object, children.serial,
                                         AccessRelay::Reply::Children, &surf, &pending, &matched);
    if (fault.failed || !matched)
    {
        return fault;
    }
    Wire::AccessChildren relayed = children;
    relayed.serial = pending.reader_serial;
    ToReader(relayed);
    return Fault();
}

Server::Fault Server::OnAccessString(Client* client, uint32_t object,
                                     const Wire::AccessString& string)
{
    if (!Wire::ValidAccessString(string))
    {
        return Failure(ErrorCode::BadMessage, "bad access string");
    }
    Surf* surf = nullptr;
    AccessRelay::Pending pending = {};
    bool matched = false;
    const Fault fault = MatchAccessReply(client, object, string.serial, AccessRelay::Reply::String,
                                         &surf, &pending, &matched);
    if (fault.failed || !matched)
    {
        return fault;
    }
    Wire::AccessString relayed = string;
    relayed.serial = pending.reader_serial;
    ToReader(relayed);
    return Fault();
}

Server::Fault Server::OnAccessRange(Client* client, uint32_t object, Wire::AccessRange range)
{
    if (!Wire::ValidAccessRange(range))
    {
        return Failure(ErrorCode::BadMessage, "bad access range");
    }
    Surf* surf = nullptr;
    AccessRelay::Pending pending = {};
    bool matched = false;
    const Fault fault = MatchAccessReply(client, object, range.serial, AccessRelay::Reply::Range,
                                         &surf, &pending, &matched);
    if (fault.failed || !matched)
    {
        return fault;
    }
    range.serial = pending.reader_serial;
    for (uint32_t index = 0; index < range.count; ++index)
    {
        Wire::AccessRectangle& one = range.rectangles[index];
        ClampToSurface(surf->current != nullptr ? surf->current->width : 0,
                       surf->current != nullptr ? surf->current->height : 0, &one.x, &one.y,
                       &one.width, &one.height);
    }
    ToReader(range);
    return Fault();
}

Server::Fault Server::OnAccessDone(Client* client, uint32_t object, const Wire::AccessDone& done)
{
    if (!Wire::ValidAccessDone(done))
    {
        return Failure(ErrorCode::BadMessage, "bad access done");
    }
    Surf* surf = nullptr;
    AccessRelay::Pending pending = {};
    bool matched = false;
    const Fault fault = MatchAccessReply(client, object, done.serial, AccessRelay::Reply::Done,
                                         &surf, &pending, &matched);
    if (fault.failed || !matched)
    {
        return fault;
    }
    Wire::AccessDone relayed = done;
    relayed.serial = pending.reader_serial;
    ToReader(relayed);
    return Fault();
}

Server::Fault Server::OnAccessEvent(Client* client, uint32_t object, const Wire::AccessEvent& event)
{
    if (!Wire::ValidAccessEvent(event))
    {
        return Failure(ErrorCode::BadMessage, "bad access event");
    }
    const Surf* surf = FindSurf(*client, object);
    if (m_reader == 0 || surf == nullptr || !AccessReachable(surf) ||
        event.kind > static_cast<uint32_t>(UI::SemanticEvent::Reset))
    {
        return Fault();
    }
    Wire::AccessEvent relayed = event;
    relayed.window = surf->id;
    switch (m_access.Event(client->id, m_now))
    {
    case AccessRelay::Pass::Drop:
        return Fault();
    case AccessRelay::Pass::Reset:
        relayed = {};
        relayed.window = surf->id;
        relayed.kind = static_cast<uint32_t>(UI::SemanticEvent::Reset);
        break;
    case AccessRelay::Pass::Send:
        ClampToSurface(surf->current->width, surf->current->height, &relayed.x, &relayed.y,
                       &relayed.width, &relayed.height);
        break;
    }
    ToReader(relayed);
    return Fault();
}

Server::Fault Server::OnAccessAnnounce(Client* client, const Wire::AccessAnnounce& announce)
{
    if (!Wire::ValidAccessAnnounce(announce))
    {
        return Failure(ErrorCode::BadMessage, "bad access announce");
    }
    if (m_reader == 0 || !OwnsKeyboard(client) || Closed() || !m_access.Announce(client->id, m_now))
    {
        return Fault();
    }
    Wire::AccessAnnounce relayed = announce;
    relayed.window = m_focused;
    ToReader(relayed);
    return Fault();
}

void Server::ExpireAccess()
{
    std::vector<AccessRelay::Pending> expired;
    m_access.Expire(m_now, &expired);
    for (const AccessRelay::Pending& pending : expired)
    {
        ReplyToReader(pending.reply, pending.reader_serial, Wire::AccessTimeout);
    }
}

} // namespace FeatherOS::Desktop
