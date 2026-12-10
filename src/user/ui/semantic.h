#ifndef FEATHEROS_USER_UI_SEMANTIC_H
#define FEATHEROS_USER_UI_SEMANTIC_H

#include "event.h"
#include "geometry.h"

#include <stddef.h>
#include <stdint.h>

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::UI
{

class Widget;
class Window;

// The semantic tree a screen reader walks (design 2.1, 2.2). A widget is a node with sub 0; a
// control with items names each item with a sub of its own (a list's row by its key, a table's row
// by `key << 8` and its cell by `key << 8 | (column + 1)`, its column header by `column + 1`).
struct NodeId
{
    uint32_t widget = 0;
    uint32_t sub = 0;

    bool operator==(const NodeId& other) const
    {
        return widget == other.widget && sub == other.sub;
    }
};

// Bits, numbered as on the wire.
enum class State : uint32_t
{
    Enabled = 1U << 0,
    Visible = 1U << 1,
    Focusable = 1U << 2,
    Focused = 1U << 3,
    Pressed = 1U << 4,
    Checked = 1U << 5,
    Mixed = 1U << 6,
    Selected = 1U << 7,
    Expanded = 1U << 8,
    HasPopup = 1U << 9,
    ReadOnly = 1U << 10,
    Invalid = 1U << 11,
    Busy = 1U << 12,
    Modal = 1U << 13,
    Multiline = 1U << 14,
    Protected = 1U << 15,
    Default = 1U << 16,
    SortedUp = 1U << 17,
    SortedDown = 1U << 18,
    Clipped = 1U << 19,
    Composing = 1U << 20,
};

constexpr uint32_t Mask(State state)
{
    return static_cast<uint32_t>(state);
}

// Each is the effect of a key or a click (design 2.1), and a bit of a node's `actions`.
enum class Action : uint32_t
{
    Press = 1U << 0,
    Toggle = 1U << 1,
    Increment = 1U << 2,
    Decrement = 1U << 3,
    SetValue = 1U << 4,
    SetText = 1U << 5,
    SetSelection = 1U << 6,
    Select = 1U << 7,
    Sort = 1U << 8,
    ShowMenu = 1U << 9,
    Dismiss = 1U << 10,
    Focus = 1U << 11,
    Reveal = 1U << 12,
};

constexpr uint32_t Mask(Action action)
{
    return static_cast<uint32_t>(action);
}

enum class Relation : uint8_t
{
    None,
    LabelledBy,
    Controls,
    PopupOf,
    ErrorMessage,
};

// What a widget tells a listener (Widget::Notify). The node says which; the listener asks
// Describe for the rest. `State` is any change of the node that the other kinds do not name: its
// name, its role, a flag.
enum class SemanticEvent : uint8_t
{
    Focus,
    Caret,
    Value,
    State,
    Text,
    Selection,
    Children,
    Reset,
    Announce,
};

// The status numbers of design 2.3.
enum class AccessStatus : uint32_t
{
    Ok = 0,
    NoSuchNode = 1,
    Refused = 2,
};

constexpr uint32_t NoOffset = 0xFFFFFFFFU;

// What Widget::Describe fills. The strings are views into the widget, valid until it changes; a
// protected field's value is empty. Rectangles are in the surface's pixels.
struct SemanticNode
{
    NodeId id;
    NodeId parent;
    Role role = Role::Generic;
    std::string_view name;
    std::string_view value;
    std::string_view description;
    std::string_view shortcut;
    // Widget::Identifier for a widget's own node (sub 0), empty for an item. App-chosen: a reader
    // treats it as untrusted, like the name.
    std::string_view identifier;
    uint32_t states = 0;
    uint32_t actions = 0;
    Rectangle bounds{0, 0, 0, 0};
    // A number in place of `value` when set (a slider, a progress bar).
    bool has_range = false;
    int32_t number = 0;
    int32_t minimum = 0;
    int32_t maximum = 0;
    int32_t step = 0;
    // Place in a set: 1-based, 0 for none.
    uint32_t set_size = 0;
    uint32_t set_index = 0;
    // Bytes (clusters for a protected field), NoOffset for none.
    uint32_t text_length = NoOffset;
    uint32_t caret = NoOffset;
    uint32_t anchor = NoOffset;
    Relation relation = Relation::None;
    NodeId relation_node;
};

// The key of every item of a collection: a counter of the collection's own, so an item keeps its
// key through sorts and removals of others, and a removed item's key is never given again. Keys
// rise with the index, so a lookup is a binary search. When the counter reaches `largest` the
// items are numbered again from 1, which the caller tells with `Children` (the table's rows reach
// 2^24 - 1, and then every sub changes).
class ItemKeys
{
public:
    explicit ItemKeys(uint32_t largest = UINT32_MAX);

    // The new item's key. `renumbered` says whether all keys changed.
    uint32_t Add(bool* renumbered = nullptr);
    void Remove(size_t index);
    // Forgets the items, not the counter.
    void Clear();
    size_t Size() const;
    // 0 past the end.
    uint32_t KeyAt(size_t index) const;
    // SIZE_MAX for a key no item has.
    size_t IndexOf(uint32_t key) const;

private:
    std::vector<uint32_t> m_keys;
    uint32_t m_next;
    uint32_t m_largest;
};

// A widget's rectangle, or one of its own given in its coordinates, in the surface's pixels.
Rectangle ToSurface(const Widget& widget, const Rectangle& area);
// The part of `area` (in `widget`'s coordinates) that no ancestor's bounds cut; false when none.
bool VisiblePart(const Widget& widget, const Rectangle& area, Rectangle* visible);

// The widget with this id in the window's content or one of its layers; null for one that was
// removed, whenever it was.
Widget* FindWidget(const Window& window, uint32_t id);

// Counts what the toolkit builds for a reader: events sent to a listener and nodes described
// through DescribeNode or the walk. With no listener and no query both stay 0 (design I21).
struct SemanticCounters
{
    uint64_t events = 0;
    uint64_t nodes = 0;
};
const SemanticCounters& SemanticStats();
void ResetSemanticStats();
// For the root: one event was built.
void CountSemanticEvent();

// The queries a reader makes (design 2.3), over the window's trees. A node under a layer that
// traps focus is reachable only while it is inside the topmost such layer.
AccessStatus DescribeNode(const Window& window, NodeId id, SemanticNode* node);
// Lists up to `capacity` children from `first`; `total` is all of them.
AccessStatus ListChildren(const Window& window, NodeId id, size_t first, NodeId* out,
                          size_t capacity, size_t* count, size_t* total);
// Refused unless the node exists, is active, inside the trapping layer, and lists the action.
AccessStatus PerformAction(Window& window, NodeId id, Action action, int32_t value = 0,
                           std::string_view text = {});

// The nodes in tree order: the content, then each layer, each node after its parent. Stops at
// MaximumWalkNodes nodes and MaximumWalkDepth levels.
constexpr size_t MaximumWalkNodes = 4096;
constexpr size_t MaximumWalkDepth = 64;
struct WalkedNode
{
    SemanticNode node;
    size_t depth;
    // The same text as node.identifier: Widget::Identifier for its own node, empty for an item; a
    // view valid until the widget changes.
    std::string_view identifier;
};
std::vector<WalkedNode> WalkTree(const Window& window);

// A line per node: two spaces of indent per level, the role, "the name", =value (a number or a
// quoted string, left out when there is none), #"the identifier" (only when set), {the states}, and
// x,y wxh, unless `with_bounds` is false. Strings stop at 255 bytes and show control characters
// as \xNN.
std::string DumpTree(const Window& window, bool with_bounds = true);
// One line of DumpTree, without the newline.
std::string DumpNodeLine(const WalkedNode& walked, bool with_bounds = true);
// A string as a dump writes it inside quotes: quotes, backslashes and control bytes escaped, cut
// past 255 bytes. For text a program chose, so that it cannot forge a line.
std::string DumpEscaped(std::string_view text);

// Decimal digits and nothing else, as an anchor in a SetSelection's text; false when it is not.
bool ParseDecimal(std::string_view text, uint32_t* value);

const char* RoleName(Role role);
const char* StateName(State state);

} // namespace FeatherOS::UI

#endif
