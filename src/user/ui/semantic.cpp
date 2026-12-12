#include "semantic.h"

#include "root.h"
#include "widget.h"
#include "window.h"

#include <algorithm>
#include <charconv>
#include <unordered_map>
#include <unordered_set>

namespace FeatherOS::UI
{

namespace
{

SemanticCounters g_counters;

constexpr size_t MaximumDumpString = 255;
constexpr size_t ChildrenPerCall = 64;

constexpr const char* RoleNames[] = {
    "Generic",  "Group",       "Label",      "Badge",    "Button",
    "CheckBox", "RadioButton", "RadioGroup", "Switch",   "SegmentedControl",
    "Slider",   "ProgressBar", "TextField",  "TextArea", "ScrollView",
    "TabList",  "Tab",         "TabPanel",   "List",     "ListItem",
    "Table",    "IconGrid",    "Menu",       "MenuItem", "Dialog",
    "Alert",    "Toast",       "Tooltip",    "Window",   "Pane",
    "Heading",  "Image",       "Separator",  "MenuBar",  "ColumnHeader",
    "Row",      "Cell",        "Terminal",   "Canvas",
};

constexpr const char* StateNames[] = {
    "Enabled",   "Visible",   "Focusable", "Focused",  "Pressed",    "Checked", "Mixed",
    "Selected",  "Expanded",  "HasPopup",  "ReadOnly", "Invalid",    "Busy",    "Modal",
    "Multiline", "Protected", "Default",   "SortedUp", "SortedDown", "Clipped", "Composing",
};

uint64_t KeyOf(NodeId id)
{
    return (uint64_t{id.widget} << 32) | id.sub;
}

// Every widget of the window by id, built once for a walk.
using WidgetIndex = std::unordered_map<uint32_t, const Widget*>;

void IndexTree(const Widget* top, WidgetIndex* index)
{
    std::vector<const Widget*> pending{top};
    while (!pending.empty())
    {
        const Widget* widget = pending.back();
        pending.pop_back();
        index->emplace(widget->Id(), widget);
        for (size_t child = 0; child < widget->ChildCount(); ++child)
        {
            pending.push_back(widget->ChildAt(child));
        }
    }
}

// A menu or a tooltip is a surface of its own with a root of its own; a reader sees it as the last
// child of the window's content, a popup of the widget it came from.
struct Popup
{
    const Widget* widget;
    uint32_t anchor;
};

uint32_t ContentId(const Window& window)
{
    const Widget* content = window.GetRoot().Content();
    return content != nullptr ? content->Id() : 0;
}

std::vector<Popup> OpenPopups(const Window& window)
{
    std::vector<Popup> popups;
    if (const Widget* menu = window.OpenedMenu())
    {
        popups.push_back(
            {menu, window.MenuAnchorId() != 0 ? window.MenuAnchorId() : ContentId(window)});
        for (const Menu* child : window.OpenedSubmenus())
        {
            popups.push_back({child, popups.back().widget->Id()});
        }
    }
    if (const Widget* tip = window.OpenedTooltip())
    {
        const Widget* target = window.TooltipTarget();
        popups.push_back({tip, target != nullptr ? target->Id() : ContentId(window)});
    }
    return popups;
}

void MarkPopup(const Window& window, const Popup& popup, SemanticNode* node)
{
    node->parent = {ContentId(window), 0};
    node->relation = Relation::PopupOf;
    node->relation_node = {popup.anchor, 0};
}

std::vector<const Widget*> TopWidgets(const Window& window)
{
    const Root& root = window.GetRoot();
    std::vector<const Widget*> tops;
    if (root.Content() != nullptr)
    {
        tops.push_back(root.Content());
    }
    for (size_t index = 0; index < root.LayerCount(); ++index)
    {
        tops.push_back(root.LayerAt(index));
    }
    for (const Popup& popup : OpenPopups(window))
    {
        tops.push_back(popup.widget);
    }
    return tops;
}

const Widget* TrappingLayer(const Root& root)
{
    for (size_t index = root.LayerCount(); index-- > 0;)
    {
        if (root.LayerOptionsAt(index).trap_focus && root.LayerAt(index)->Visible())
        {
            return root.LayerAt(index);
        }
    }
    return nullptr;
}

void Walk(const WidgetIndex& index, const Widget& widget, uint32_t sub, size_t depth,
          std::unordered_set<uint64_t>* seen, std::vector<WalkedNode>* out)
{
    if (out->size() >= MaximumWalkNodes || depth >= MaximumWalkDepth ||
        !seen->insert(KeyOf({widget.Id(), sub})).second)
    {
        return;
    }
    WalkedNode walked;
    walked.depth = depth;
    ++g_counters.nodes;
    if (!widget.Describe(sub, &walked.node))
    {
        return;
    }
    walked.node.id = {widget.Id(), sub};
    walked.node.identifier = sub == 0 ? std::string_view(widget.Identifier()) : std::string_view();
    walked.identifier = walked.node.identifier;
    out->push_back(walked);
    NodeId children[ChildrenPerCall];
    size_t first = 0;
    for (;;)
    {
        size_t total = 0;
        const size_t count = widget.SemanticChildren(sub, first, children, ChildrenPerCall, &total);
        for (size_t at = 0; at < count; ++at)
        {
            const auto found = index.find(children[at].widget);
            if (found != index.end())
            {
                Walk(index, *found->second, children[at].sub, depth + 1, seen, out);
            }
        }
        first += count;
        if (count == 0 || first >= total || out->size() >= MaximumWalkNodes)
        {
            break;
        }
    }
}

void AppendEscaped(std::string* line, std::string_view text)
{
    static constexpr char Hex[] = "0123456789abcdef";
    bool cut = false;
    if (text.size() > MaximumDumpString)
    {
        size_t end = MaximumDumpString;
        while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0U) == 0x80U)
        {
            --end;
        }
        text = text.substr(0, end);
        cut = true;
    }
    for (const char character : text)
    {
        const unsigned char byte = static_cast<unsigned char>(character);
        if (character == '"' || character == '\\')
        {
            line->push_back('\\');
            line->push_back(character);
        }
        else if (byte < 0x20 || byte == 0x7F)
        {
            line->append("\\x");
            line->push_back(Hex[byte >> 4]);
            line->push_back(Hex[byte & 15U]);
        }
        else
        {
            line->push_back(character);
        }
    }
    if (cut)
    {
        line->append("...");
    }
}

} // namespace

std::string DumpEscaped(std::string_view text)
{
    std::string escaped;
    AppendEscaped(&escaped, text);
    return escaped;
}

ItemKeys::ItemKeys(uint32_t largest) : m_next(1), m_largest(largest) {}

uint32_t ItemKeys::Add(bool* renumbered)
{
    if (renumbered != nullptr)
    {
        *renumbered = false;
    }
    if (m_next > m_largest)
    {
        for (size_t index = 0; index < m_keys.size(); ++index)
        {
            m_keys[index] = static_cast<uint32_t>(index + 1);
        }
        m_next = m_keys.size() + 1;
        if (renumbered != nullptr)
        {
            *renumbered = true;
        }
    }
    const uint32_t key = static_cast<uint32_t>(m_next++);
    m_keys.push_back(key);
    return key;
}

void ItemKeys::Remove(size_t index)
{
    if (index < m_keys.size())
    {
        m_keys.erase(m_keys.begin() + static_cast<std::ptrdiff_t>(index));
    }
}

void ItemKeys::Clear()
{
    m_keys.clear();
}

size_t ItemKeys::Size() const
{
    return m_keys.size();
}

uint32_t ItemKeys::KeyAt(size_t index) const
{
    return index < m_keys.size() ? m_keys[index] : 0;
}

size_t ItemKeys::IndexOf(uint32_t key) const
{
    const auto found = std::lower_bound(m_keys.begin(), m_keys.end(), key);
    return found != m_keys.end() && *found == key ? static_cast<size_t>(found - m_keys.begin())
                                                  : SIZE_MAX;
}

Rectangle ToSurface(const Widget& widget, const Rectangle& area)
{
    int64_t x = area.x;
    int64_t y = area.y;
    for (const Widget* current = &widget; current != nullptr; current = current->Parent())
    {
        x += current->Bounds().x;
        y += current->Bounds().y;
    }
    return {Saturate(x), Saturate(y), area.width, area.height};
}

bool VisiblePart(const Widget& widget, const Rectangle& area, Rectangle* visible)
{
    int64_t left = area.x;
    int64_t top = area.y;
    int64_t right = int64_t{area.x} + area.width;
    int64_t bottom = int64_t{area.y} + area.height;
    int64_t offset_x = 0;
    int64_t offset_y = 0;
    for (const Widget* current = &widget; current != nullptr; current = current->Parent())
    {
        const Rectangle bounds = current->Bounds();
        left = std::max<int64_t>(left, 0);
        top = std::max<int64_t>(top, 0);
        right = std::min<int64_t>(right, bounds.width);
        bottom = std::min<int64_t>(bottom, bounds.height);
        if (left >= right || top >= bottom)
        {
            return false;
        }
        left += bounds.x;
        right += bounds.x;
        top += bounds.y;
        bottom += bounds.y;
        offset_x += bounds.x;
        offset_y += bounds.y;
    }
    *visible = {Saturate(left - offset_x), Saturate(top - offset_y), Saturate(right - left),
                Saturate(bottom - top)};
    return true;
}

Widget* FindWidget(const Window& window, uint32_t id)
{
    if (id == 0)
    {
        return nullptr;
    }
    for (const Widget* top : TopWidgets(window))
    {
        std::vector<const Widget*> pending{top};
        while (!pending.empty())
        {
            const Widget* widget = pending.back();
            pending.pop_back();
            if (widget->Id() == id)
            {
                return const_cast<Widget*>(widget);
            }
            for (size_t child = 0; child < widget->ChildCount(); ++child)
            {
                pending.push_back(widget->ChildAt(child));
            }
        }
    }
    return nullptr;
}

const SemanticCounters& SemanticStats()
{
    return g_counters;
}

void ResetSemanticStats()
{
    g_counters = {};
}

void CountSemanticEvent()
{
    ++g_counters.events;
}

AccessStatus DescribeNode(const Window& window, NodeId id, SemanticNode* node)
{
    const Widget* widget = FindWidget(window, id.widget);
    if (widget == nullptr)
    {
        return AccessStatus::NoSuchNode;
    }
    ++g_counters.nodes;
    if (!widget->Describe(id.sub, node))
    {
        return AccessStatus::NoSuchNode;
    }
    node->id = id;
    node->identifier = id.sub == 0 ? std::string_view(widget->Identifier()) : std::string_view();
    if (id.sub == 0)
    {
        for (const Popup& popup : OpenPopups(window))
        {
            if (popup.widget == widget)
            {
                MarkPopup(window, popup, node);
            }
        }
    }
    return AccessStatus::Ok;
}

AccessStatus ListChildren(const Window& window, NodeId id, size_t first, NodeId* out,
                          size_t capacity, size_t* count, size_t* total)
{
    const Widget* widget = FindWidget(window, id.widget);
    *count = 0;
    *total = 0;
    SemanticNode probe;
    if (widget == nullptr || !widget->Describe(id.sub, &probe))
    {
        return AccessStatus::NoSuchNode;
    }
    *count = widget->SemanticChildren(id.sub, first, out, capacity, total);
    if (id.sub == 0 && widget == window.GetRoot().Content())
    {
        for (const Popup& popup : OpenPopups(window))
        {
            const size_t place = (*total)++;
            if (place >= first && place - first < capacity)
            {
                out[place - first] = {popup.widget->Id(), 0};
                *count = place - first + 1;
            }
        }
    }
    return AccessStatus::Ok;
}

AccessStatus PerformAction(Window& window, NodeId id, Action action, int32_t value,
                           std::string_view text)
{
    Widget* widget = FindWidget(window, id.widget);
    if (widget == nullptr)
    {
        return AccessStatus::NoSuchNode;
    }
    SemanticNode node;
    if (!widget->Describe(id.sub, &node))
    {
        return AccessStatus::NoSuchNode;
    }
    const Widget* trap = TrappingLayer(window.GetRoot());
    if (!widget->Active() || (node.states & Mask(State::Enabled)) == 0 ||
        (node.actions & Mask(action)) == 0 || (trap != nullptr && !widget->Within(*trap)))
    {
        return AccessStatus::Refused;
    }
    bool done = false;
    switch (action)
    {
    case Action::Focus:
        done = window.SetFocus(widget, FocusSource::Keyboard);
        break;
    case Action::Reveal:
        if (id.sub == 0)
        {
            const Rectangle bounds = widget->Bounds();
            widget->Reveal({0, 0, bounds.width, bounds.height});
            done = true;
        }
        else
        {
            done = widget->Perform(id.sub, action, value, text);
        }
        break;
    default:
        done = widget->Perform(id.sub, action, value, text);
        break;
    }
    return done ? AccessStatus::Ok : AccessStatus::Refused;
}

std::vector<WalkedNode> WalkTree(const Window& window)
{
    WidgetIndex index;
    const std::vector<const Widget*> tops = TopWidgets(window);
    for (const Widget* top : tops)
    {
        IndexTree(top, &index);
    }
    std::vector<WalkedNode> nodes;
    std::unordered_set<uint64_t> seen;
    const std::vector<Popup> popups = OpenPopups(window);
    for (size_t at = 0; at + popups.size() < tops.size(); ++at)
    {
        Walk(index, *tops[at], 0, 0, &seen, &nodes);
    }
    for (const Popup& popup : popups)
    {
        const size_t first = nodes.size();
        Walk(index, *popup.widget, 0, 1, &seen, &nodes);
        if (nodes.size() > first)
        {
            MarkPopup(window, popup, &nodes[first].node);
        }
    }
    return nodes;
}

bool ParseDecimal(std::string_view text, uint32_t* value)
{
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), *value);
    return !text.empty() && parsed.ec == std::errc() && parsed.ptr == text.data() + text.size();
}

const char* RoleName(Role role)
{
    const size_t index = static_cast<size_t>(role);
    return index < sizeof(RoleNames) / sizeof(RoleNames[0]) ? RoleNames[index] : RoleNames[0];
}

const char* StateName(State state)
{
    for (size_t bit = 0; bit < sizeof(StateNames) / sizeof(StateNames[0]); ++bit)
    {
        if (Mask(state) == (1U << bit))
        {
            return StateNames[bit];
        }
    }
    return "";
}

std::string DumpNodeLine(const WalkedNode& walked, bool with_bounds)
{
    const SemanticNode& node = walked.node;
    std::string line(walked.depth * 2, ' ');
    line += RoleName(node.role);
    line += " \"";
    AppendEscaped(&line, node.name);
    line += '"';
    if (node.has_range)
    {
        line += " =" + std::to_string(node.number);
    }
    else if (!node.value.empty())
    {
        line += " =\"";
        AppendEscaped(&line, node.value);
        line += '"';
    }
    if (!walked.identifier.empty())
    {
        line += " #\"";
        AppendEscaped(&line, walked.identifier);
        line += '"';
    }
    line += " {";
    bool first = true;
    for (size_t bit = 0; bit < sizeof(StateNames) / sizeof(StateNames[0]); ++bit)
    {
        if ((node.states & (1U << bit)) != 0)
        {
            line += first ? "" : ",";
            line += StateNames[bit];
            first = false;
        }
    }
    line += '}';
    if (with_bounds)
    {
        line += ' ' + std::to_string(node.bounds.x) + ',' + std::to_string(node.bounds.y) + ' ' +
                std::to_string(node.bounds.width) + 'x' + std::to_string(node.bounds.height);
    }
    return line;
}

std::string DumpTree(const Window& window, bool with_bounds)
{
    std::string text;
    for (const WalkedNode& walked : WalkTree(window))
    {
        text += DumpNodeLine(walked, with_bounds);
        text += '\n';
    }
    return text;
}

} // namespace FeatherOS::UI
